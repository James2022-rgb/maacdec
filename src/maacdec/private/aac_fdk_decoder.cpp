// TU header --------------------------------------------
#include "maacdec/public/aac_fdk_decoder.h"

// c++ system headers -----------------------------------
#include <cstring>
#include <vector>

// external headers -------------------------------------
#include "aacdecoder_lib.h"

// public project headers -------------------------------
#include "mbase/public/assert.h"
#include "mbase/public/log.h"

namespace maacdec {

std::unique_ptr<AacFdkDecoder> AacFdkDecoder::Create(uint8_t const* asc_data, uint32_t asc_size) {
  HANDLE_AACDECODER handle = aacDecoder_Open(TT_MP4_RAW, /*nrOfLayers=*/1);
  if (handle == nullptr) {
    MBASE_LOG_ERROR("AacFdkDecoder: aacDecoder_Open returned null.");
    return nullptr;
  }

  // ConfigRaw takes per-layer arrays; we have a single layer.
  UCHAR* conf_buffers[1]   = { const_cast<UCHAR*>(asc_data) };
  UINT   conf_lengths[1]   = { asc_size };
  AAC_DECODER_ERROR const err = aacDecoder_ConfigRaw(handle, conf_buffers, conf_lengths);
  if (err != AAC_DEC_OK) {
    MBASE_LOG_ERROR("AacFdkDecoder: aacDecoder_ConfigRaw failed: 0x{:04x}", static_cast<uint32_t>(err));
    aacDecoder_Close(handle);
    return nullptr;
  }

  auto decoder = std::unique_ptr<AacFdkDecoder>(new AacFdkDecoder{});
  decoder->handle_ = handle;
  return decoder;
}

AacFdkDecoder::~AacFdkDecoder() {
  if (handle_ != nullptr) {
    aacDecoder_Close(static_cast<HANDLE_AACDECODER>(handle_));
    handle_ = nullptr;
  }
}

void AacFdkDecoder::NotifyDiscontinuity() {
  next_decode_flags_ |= AACDEC_INTR | AACDEC_CLRHIST;
}

AacFdkDecoder::StreamInfo AacFdkDecoder::stream_info() const {
  CStreamInfo const* info = aacDecoder_GetStreamInfo(static_cast<HANDLE_AACDECODER>(handle_));
  StreamInfo out{};
  if (info != nullptr) {
    out.sample_rate   = static_cast<uint32_t>(info->sampleRate   > 0 ? info->sampleRate   : 0);
    out.channel_count = static_cast<uint32_t>(info->aacNumChannels > 0 ? info->aacNumChannels : 0);
    out.frame_size    = static_cast<uint32_t>(info->frameSize    > 0 ? info->frameSize    : 0);
  }
  return out;
}

uint32_t AacFdkDecoder::DecodeFrame(uint8_t const* aac_au, uint32_t aac_au_size,
                                    float*  out_pcm_interleaved,
                                    uint32_t out_capacity_frames) {
  HANDLE_AACDECODER const handle = static_cast<HANDLE_AACDECODER>(handle_);

  // Feed the entire AU. libfdk-aac copies as much as it can fit in
  // its internal buffer; for raw MP4 frames the AU is small enough
  // that the whole thing is consumed in one call.
  UCHAR* in_buffers[1]   = { const_cast<UCHAR*>(aac_au) };
  UINT   in_sizes[1]     = { aac_au_size };
  UINT   bytes_valid     = aac_au_size;
  AAC_DECODER_ERROR const fill_err = aacDecoder_Fill(handle, in_buffers, in_sizes, &bytes_valid);
  if (fill_err != AAC_DEC_OK) {
    MBASE_LOG_WARN("AacFdkDecoder: aacDecoder_Fill error: 0x{:04x}", static_cast<uint32_t>(fill_err));
    return 0;
  }

  // libfdk-aac emits INT_PCM (= int16_t in the default build). Decode
  // into a stack/heap S16 buffer sized to the requested capacity, then
  // convert to float for the caller.
  std::vector<INT_PCM> s16_buffer;
  s16_buffer.resize(static_cast<size_t>(out_capacity_frames) * 8u);  // upper bound: AAC supports up to 8 ch
  UINT const flags = next_decode_flags_;
  next_decode_flags_ = 0;  // self-clearing
  AAC_DECODER_ERROR const dec_err = aacDecoder_DecodeFrame(
    handle, s16_buffer.data(), static_cast<INT>(s16_buffer.size()), flags);
  if (!IS_OUTPUT_VALID(dec_err)) {
    MBASE_LOG_WARN("AacFdkDecoder: aacDecoder_DecodeFrame error: 0x{:04x}", static_cast<uint32_t>(dec_err));
    return 0;
  }

  CStreamInfo const* info = aacDecoder_GetStreamInfo(handle);
  MBASE_ASSERT(info != nullptr);
  uint32_t const frames_written = static_cast<uint32_t>(info->frameSize);
  uint32_t const channels       = static_cast<uint32_t>(info->aacNumChannels);
  MBASE_ASSERT_MSG(frames_written <= out_capacity_frames,
    "AAC frame exceeds caller-supplied PCM capacity");

  // Convert S16 -> float32, interleaved.
  uint32_t const total_samples = frames_written * channels;
  for (uint32_t i = 0; i < total_samples; ++i) {
    out_pcm_interleaved[i] = static_cast<float>(s16_buffer[i]) * (1.0f / 32768.0f);
  }
  return frames_written;
}

} // namespace maacdec
