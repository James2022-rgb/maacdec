#pragma once

// c++ system headers -----------------------------------
#include <cstdint>
#include <vector>

namespace maacdec {

/// Pull-style source of raw AAC access units (the bytes a single
/// `AacFdkDecoder::DecodeFrame` consumes), abstracted so maacdec does
/// not have to know whether the bytes came from an MP4 demuxer, an
/// ADTS/LATM demuxer, a network stream, or a fuzzer corpus.
///
/// Sample numbering matches the MP4 / L-SMASH convention: 1-indexed
/// in decode order. AAC streams have no display-vs-decode permutation.
class IAacSampleSource {
public:
  virtual ~IAacSampleSource() = default;

  virtual uint32_t total_sample_count() const = 0;

  /// Returns the bytes of sample `sample_no` (1-indexed) as one
  /// owned vector. Empty vector signals end-of-stream / error.
  virtual std::vector<uint8_t> GetSampleByDecodeNo(uint32_t sample_no) = 0;
};

} // namespace maacdec
