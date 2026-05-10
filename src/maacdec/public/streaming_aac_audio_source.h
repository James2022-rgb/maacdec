#pragma once

// c++ headers ------------------------------------------
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

// public project headers -------------------------------
#include "mbase/public/access.h"
#include "mbase/public/com/com.h"
#include "mbase/public/com/com-refcount_template.h"

#include "maudio/public/maudio.h"
#include "maudio/public/maudio_player.h"
#include "maudio/public/maudio_allocator.h"

// project headers --------------------------------------
#include "maacdec/public/aac_fdk_decoder.h"
#include "maacdec/public/aac_sample_source.h"

namespace maacdec {

/// `maudio::IAudioSource` implementation that decodes AAC samples
/// from an `IAacSampleSource` on demand instead of preloading the
/// entire track.
///
/// On each `OnAudioRequested(first_frame, ...)` call from
/// `maudio::IAudioPlayer`'s worker thread, this source pulls more
/// AAC AUs from the sample source, decodes them via `AacFdkDecoder`,
/// and memcpies the requested chunk out of an internal pending-PCM
/// buffer. The sample source + decoder are accessed only on the
/// audio worker thread (= no synchronization needed) EXCEPT for
/// `Seek`, which is callable from any thread and uses an internal
/// mutex to coordinate with the worker.
///
/// Sequential playback is the common case. A request whose
/// `first_frame` is below the already-served running total is
/// treated as end-of-stream; a request whose `first_frame` is above
/// it is served by decode-and-discard until they match.
class StreamingAacAudioSource final
  : public mbase::ReferenceCountedBaseTemplate<maudio::IAudioSource>
{
public:
  using BaseType = mbase::ReferenceCountedBaseTemplate<maudio::IAudioSource>;

  /// Builds a refcounted instance that owns `sample_source` and
  /// `decoder`. `allocator` is used to allocate the object (matching
  /// `IStoredPcmAudioSource::Create`'s convention).
  static StreamingAacAudioSource* Create(
    maudio::IAllocator* allocator,
    maudio::AudioFormat const& format,
    std::unique_ptr<IAacSampleSource> sample_source,
    std::unique_ptr<AacFdkDecoder> decoder);

  StreamingAacAudioSource(
    maudio::AudioFormat const& format,
    std::unique_ptr<IAacSampleSource> sample_source,
    std::unique_ptr<AacFdkDecoder> decoder
  );
  ~StreamingAacAudioSource() override;
  MBASE_DISALLOW_COPY_MOVE(StreamingAacAudioSource);

  /// IMbUnknown
  MBASE_NO_THROW IMbUnknown::Result MBASE_STDCALL QueryInterface(MbUuid const& uuid, void** out_interface) override;

  /// IAudioSource
  MBASE_NO_THROW void MBASE_STDCALL GetAudioFormat(maudio::AudioFormat& out_format) override;
  MBASE_NO_THROW uint32_t MBASE_STDCALL OnAudioRequested(
    uint32_t first_frame,
    float* out_frames,
    uint32_t frame_count
  ) override;

  /// Reposition the source to start serving from `target_frame`
  /// (relative to the BEGINNING of the stream).
  ///
  /// `expected_next_first_frame` should be the value the audio
  /// player will pass as `first_frame` on its next
  /// `OnAudioRequested` call -- typically `IAudioPlayer::
  /// GetCurrentFrameOffset()` read just before this call. Setting
  /// the source's internal `served_frames_` counter to that value
  /// keeps it in sync with the player's monotonic frame counter, so
  /// the next request is served immediately rather than dragged
  /// through a huge skip-decode loop.
  ///
  /// The caller does NOT need to (and should NOT) call
  /// `IAudioPlayer::SetAudioSource(source)` afterwards -- doing so
  /// would deadlock because maudio's worker holds `work_mutex_`
  /// throughout its inner loop and our streaming source never
  /// returns 0 mid-track. Just keep the same source and let the
  /// worker pick up the new position on its next request.
  ///
  /// Thread-safe -- shares `state_mutex_` with `OnAudioRequested`.
  void Seek(uint32_t target_frame, uint32_t expected_next_first_frame);

  /// AAC frame size (samples per channel per AU). Populated from the
  /// sample source's audio summary at construction (= 1024 for AAC-LC).
  /// Used by callers to convert frame seeks into AU boundaries and
  /// to size the playback progress display.
  uint32_t samples_per_au() const { return samples_per_au_; }

  /// Pause / resume audio. While paused, `OnAudioRequested` returns
  /// silence (zeros) and does NOT consume AAC AUs from the demuxer
  /// or advance `decoded_frames_total()`; `served_frames_` keeps
  /// tracking the player's running counter so the resume hits the
  /// fast path. Lock-free atomic; safe to call from any thread.
  void SetPaused(bool paused) { paused_.store(paused, std::memory_order_release); }
  bool paused() const { return paused_.load(std::memory_order_acquire); }

  /// Cumulative count of decoded PCM frames actually served to the
  /// player (= excludes silence served while paused). Use this as
  /// the master audio clock when driving a synced video display:
  /// `audio_time_secs = decoded_frames_total() / sample_rate`.
  /// Reset by `Seek` to the seeked frame.
  uint64_t decoded_frames_total() const {
    return decoded_frames_total_.load(std::memory_order_acquire);
  }

private:
  /// Decode AAC AUs into the pending PCM buffer until at least one
  /// AU is available, or end-of-stream. Returns true if data is
  /// available, false on EOS.
  bool EnsurePcmAvailable_locked();

  maudio::AudioFormat                     format_{};
  // Owned by this source. After construction `OnAudioRequested` and
  // `Seek` mutate them under `state_mutex_`.
  std::unique_ptr<IAacSampleSource>       sample_source_;
  std::unique_ptr<AacFdkDecoder>          decoder_;

  uint32_t total_au_count_   = 0;
  uint32_t samples_per_au_   = 1024;  // AAC-LC default; updated on first decode if different

  std::mutex state_mutex_;
  // All members below are guarded by `state_mutex_` (except as noted).
  uint32_t  next_au_to_decode_   = 1;   // 1-indexed
  std::vector<float> tmp_pcm_;          // capacity for one AU worth of interleaved float PCM
  uint32_t  pending_head_frames_ = 0;
  uint32_t  pending_tail_frames_ = 0;
  uint64_t  served_frames_       = 0;   // cumulative since last Seek (or since construction); includes silence served while paused

  /// Pause flag (atomic, lock-free). Set by `SetPaused` from any thread.
  std::atomic<bool>     paused_                = false;
  /// Decoded-PCM frames actually served (= excludes silence). Read by
  /// the main thread as the master audio clock; written by the audio
  /// worker thread under `state_mutex_` (also published atomically so
  /// the main-thread read is lock-free).
  std::atomic<uint64_t> decoded_frames_total_  = 0;
};

} // namespace maacdec
