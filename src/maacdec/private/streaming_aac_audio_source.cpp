// TU header --------------------------------------------
#include "maacdec/public/streaming_aac_audio_source.h"

// c++ system headers -----------------------------------
#include <algorithm>
#include <cstring>
#include <utility>

// public project headers -------------------------------
#include "mbase/public/assert.h"
#include "mbase/public/log.h"

namespace maacdec {

StreamingAacAudioSource::StreamingAacAudioSource(
    maudio::AudioFormat const& format,
    std::unique_ptr<IAacSampleSource> sample_source,
    std::unique_ptr<AacFdkDecoder> decoder)
  : format_(format)
  , sample_source_(std::move(sample_source))
  , decoder_(std::move(decoder))
  , total_au_count_(sample_source_->total_sample_count())
{
  // Pre-size the per-AU temp buffer for a generous AAC frame size.
  // libfdk-aac fills in the actual frameSize after the first decode;
  // we initially over-allocate for the worst-case (8 ch * 2048 SBR
  // frames). The decoded copy below adjusts to the real per-frame
  // sample count.
  tmp_pcm_.resize(2048u * 8u);
}

StreamingAacAudioSource::~StreamingAacAudioSource() = default;

StreamingAacAudioSource* StreamingAacAudioSource::Create(
    maudio::IAllocator* allocator,
    maudio::AudioFormat const& format,
    std::unique_ptr<IAacSampleSource> sample_source,
    std::unique_ptr<AacFdkDecoder> decoder)
{
  auto* source = allocator->Construct<StreamingAacAudioSource>(
    format, std::move(sample_source), std::move(decoder));
  if (!source) return nullptr;

  source->SetDeleter(
    [allocator](void* ptr) {
      allocator->Destroy(reinterpret_cast<StreamingAacAudioSource*>(ptr));
    }
  );
  return source;
}

IMbUnknown::Result StreamingAacAudioSource::QueryInterface(MbUuid const& uuid, void** out_interface) {
  if (uuid == maudio::IAudioSource::GetTypeGuid()) {
    this->AddRef();
    *out_interface = this;
    return IMbUnknown::kOk;
  }
  return BaseType::QueryInterface(uuid, out_interface);
}

void StreamingAacAudioSource::GetAudioFormat(maudio::AudioFormat& out_format) {
  out_format = format_;
}

uint32_t StreamingAacAudioSource::OnAudioRequested(
    uint32_t first_frame, float* out_frames, uint32_t frame_count)
{
  // Paused: serve silence without consuming any AAC AUs or
  // advancing `decoded_frames_total_`. Keep `served_frames_` in
  // step with the player's running counter so when the source is
  // unpaused, the next `OnAudioRequested(first_frame)` hits the
  // `first_frame == served_frames_` fast path immediately.
  if (paused_.load(std::memory_order_acquire)) {
    std::memset(out_frames, 0, sizeof(float) * frame_count * format_.channel_count);
    std::lock_guard<std::mutex> lock(state_mutex_);
    served_frames_ = static_cast<uint64_t>(first_frame) + frame_count;
    return frame_count;
  }

  std::lock_guard<std::mutex> lock(state_mutex_);

  // We only implement sequential playback within a Seek epoch. If
  // the player ever requests a frame BEFORE the served-running-total
  // (would mean the player rewound on its own without a Seek), we
  // treat it as end-of-stream.
  if (first_frame < served_frames_) {
    return 0;
  }
  // If the player skipped forward (= unusual), decode + drop
  // intermediate frames until the running total catches up.
  while (served_frames_ < first_frame) {
    uint32_t const needed = static_cast<uint32_t>(first_frame - served_frames_);
    if (!EnsurePcmAvailable_locked()) return 0;
    uint32_t const avail  = pending_tail_frames_ - pending_head_frames_;
    uint32_t const take   = std::min(needed, avail);
    pending_head_frames_ += take;
    served_frames_       += take;
    decoded_frames_total_.fetch_add(take, std::memory_order_release);
  }

  // Serve up to `frame_count` frames into the caller's buffer.
  uint32_t produced = 0;
  while (produced < frame_count) {
    if (!EnsurePcmAvailable_locked()) break;  // EOS
    uint32_t const avail = pending_tail_frames_ - pending_head_frames_;
    uint32_t const take  = std::min(frame_count - produced, avail);
    std::memcpy(
      out_frames + produced * format_.channel_count,
      tmp_pcm_.data() + pending_head_frames_ * format_.channel_count,
      sizeof(float) * take * format_.channel_count
    );
    pending_head_frames_ += take;
    produced             += take;
  }
  served_frames_ += produced;
  decoded_frames_total_.fetch_add(produced, std::memory_order_release);
  return produced;
}

bool StreamingAacAudioSource::EnsurePcmAvailable_locked() {
  if (pending_head_frames_ < pending_tail_frames_) return true;
  while (next_au_to_decode_ <= total_au_count_) {
    auto au_bytes = sample_source_->GetSampleByDecodeNo(next_au_to_decode_);
    ++next_au_to_decode_;

    uint32_t const written = decoder_->DecodeFrame(
      au_bytes.data(), static_cast<uint32_t>(au_bytes.size()),
      tmp_pcm_.data(), 2048u);
    if (written == 0) continue;  // libfdk-aac concealment / non-fatal: try next AU

    // Confirm the decoder agrees with the format we promised the
    // player at SetAudioSource time.
    auto const info = decoder_->stream_info();
    MBASE_ASSERT_MSG(info.channel_count == format_.channel_count,
      "AAC decoder channel_count diverges from the format declared at Create() time.");
    samples_per_au_      = info.frame_size;
    pending_head_frames_ = 0;
    pending_tail_frames_ = written;
    return true;
  }
  return false;
}

void StreamingAacAudioSource::Seek(uint32_t target_frame, uint32_t expected_next_first_frame) {
  std::lock_guard<std::mutex> lock(state_mutex_);

  // Round DOWN to the nearest AU boundary. AUs are 1-indexed; AU N
  // starts at frame (N-1)*samples_per_au.
  uint32_t const target_au_index = (samples_per_au_ > 0)
    ? target_frame / samples_per_au_
    : 0;
  uint32_t const target_au_no_1based = target_au_index + 1;

  next_au_to_decode_   = std::min(target_au_no_1based, total_au_count_ + 1);
  pending_head_frames_ = 0;
  pending_tail_frames_ = 0;
  // Align our running counter with what the player will request next,
  // so OnAudioRequested(first_frame=expected_next_first_frame) hits
  // the served_frames_ == first_frame fast path and serves the new
  // position immediately.
  served_frames_       = expected_next_first_frame;
  // Snap the master audio clock to the seeked position so a synced
  // video display jumps to the same place.
  decoded_frames_total_.store(target_frame, std::memory_order_release);

  decoder_->NotifyDiscontinuity();

  MBASE_LOG_INFO(
    "StreamingAacAudioSource::Seek: target_frame={} -> next_au_to_decode={} (served_frames={})",
    target_frame, next_au_to_decode_, served_frames_);
}

} // namespace maacdec
