#pragma once

// c++ system headers -----------------------------------
#include <cstdint>
#include <memory>

namespace maacdec {

/// Thin RAII wrapper around libfdk-aac's `aacDecoder_*` API.
///
/// Configured from an MP4 `esds` AudioSpecificConfig (ASC) blob (which
/// the L-SMASH demuxer extracts). Each `DecodeFrame` consumes one raw
/// AAC access unit (as stored in MP4 sample data -- not ADTS) and
/// emits interleaved float32 PCM for the caller's audio sink.
///
/// No L-SMASH dependency, no maudio dependency: any project that has
/// (ASC bytes, raw AAC frame bytes) can use this directly.
class AacFdkDecoder final {
public:
  /// Builds a decoder for raw MP4 AAC frames. Calls
  /// `aacDecoder_Open(TT_MP4_RAW, 1)` and `aacDecoder_ConfigRaw` with
  /// the supplied ASC. Returns nullptr on failure.
  static std::unique_ptr<AacFdkDecoder> Create(uint8_t const* asc_data, uint32_t asc_size);

  ~AacFdkDecoder();
  AacFdkDecoder(AacFdkDecoder const&) = delete;
  AacFdkDecoder& operator=(AacFdkDecoder const&) = delete;

  struct StreamInfo final {
    uint32_t sample_rate   = 0;  ///< Hz
    uint32_t channel_count = 0;
    /// Samples-per-channel emitted per `DecodeFrame` call -- typically
    /// 1024 for AAC-LC, 2048 for HE-AAC SBR, etc.
    uint32_t frame_size    = 0;
  };
  /// Available after the first successful `DecodeFrame`. Before that
  /// it is populated from the ASC's `aacSampleRate` / `aacNumChannels`
  /// where libfdk-aac fills them in at `ConfigRaw` time, and
  /// `frame_size` may be 0 until the first frame is decoded.
  StreamInfo stream_info() const;

  /// Decode one raw AAC AU into interleaved float32 PCM.
  ///
  /// - `aac_au` / `aac_au_size`: bytes of one MP4 sample (one AAC frame).
  /// - `out_pcm_interleaved`: receives `frames_written * channel_count`
  ///   float samples in [-1.0, 1.0], LRLR... interleaved.
  /// - `out_capacity_frames`: number of frames the buffer can hold.
  ///   Must be at least `stream_info().frame_size`.
  ///
  /// Returns the number of frames (samples-per-channel) written. Zero
  /// if the decoder needed more bits or hit a non-fatal error; the
  /// caller can simply move on to the next AU.
  uint32_t DecodeFrame(uint8_t const* aac_au, uint32_t aac_au_size,
                       float*  out_pcm_interleaved,
                       uint32_t out_capacity_frames);

  /// Tell the decoder that the next AU comes from a discontinuous
  /// position in the stream (= seek). Internally, the next
  /// `DecodeFrame` will pass `AACDEC_INTR | AACDEC_CLRHIST` so
  /// libfdk-aac resyncs internals and clears its MDCT history. The
  /// flag self-clears after one call.
  void NotifyDiscontinuity();

private:
  AacFdkDecoder() = default;

  // libfdk-aac handle (HANDLE_AACDECODER); kept as `void*` here so the
  // public header does not pull in libfdk-aac.
  void*    handle_              = nullptr;
  uint32_t next_decode_flags_   = 0;  // AACDEC_INTR / CLRHIST set by NotifyDiscontinuity
};

} // namespace maacdec
