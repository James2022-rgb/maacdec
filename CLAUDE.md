# maacdec

AAC decoder + `maudio::IAudioSource` adapter. Wraps libfdk-aac with a
small C++ surface and a streaming source that decodes on demand
(no preload-the-whole-track) for playback through `maudio`.

## Language

All code comments MUST be written in English.

## Symbols

It is forbidden to use the full width forms of symbols that have
counterparts in ASCII. e.g. `()`, `:`, `,`, `0-9`.

## Coding style

- `m<short>` library naming.
- `src/<libname>/{public,private}` layout; public include path is
  reached as `#include "maacdec/public/<file>.h"`.
- TU header (`#include "<this file>.h"`) listed first in each
  `.cpp`, then C++ system headers, then external headers, then
  public project headers, then private project headers -- each
  group separated by a blank line.
- Slabs of related includes are grouped and labeled with the
  same `// public project headers --...` style markers used in
  the existing files.

## Build

CMake-based C++23 static library. Typically consumed as a
sibling-lib `add_subdirectory(... maacdec ...)` from a parent
project's `CMakeLists.txt`. The parent **MUST** add `mbase` and
`maudio` first -- maacdec's `CMakeLists.txt` asserts both
targets already exist (no own `add_subdirectory` for them, so
the parent stays in control of which versions are used).

Target name: `maacdec`. Links `mbase` + `maudio` PUBLIC,
`fdk-aac` PRIVATE.

When adding source files to `CMakeLists.txt`, list them in
alphabetical order within each `set(...)` block.

## Directory structure

```
src/maacdec/
  public/   <- API surface
    aac_fdk_decoder.h
    aac_sample_source.h
    streaming_aac_audio_source.h
  private/  <- implementations
    aac_fdk_decoder.cpp
    streaming_aac_audio_source.cpp
```

## Public API

- `AacFdkDecoder` -- thin RAII wrapper around libfdk-aac's
  `aacDecoder_*` API. Configured from an MP4 `esds`
  AudioSpecificConfig (ASC) blob; each `DecodeFrame` consumes one
  raw AAC AU and emits interleaved float32 PCM. No demuxer and
  no maudio dependency from this type -- any project with (ASC,
  raw AAC AU bytes) can use it directly.
- `IAacSampleSource` -- pure virtual sample provider. Two methods:
  `total_sample_count()` and `GetSampleByDecodeNo(n)` returning
  the bytes of one AAC AU. Decouples `StreamingAacAudioSource`
  from any specific container source (MP4 / ADTS / network /
  fuzzer corpus all plug in via this interface).
- `StreamingAacAudioSource` -- `maudio::IAudioSource`
  implementation that decodes AAC AUs from an `IAacSampleSource`
  on demand. Has `Seek`, `SetPaused`, and a master-clock
  `decoded_frames_total()` accessor for AV sync.

The public types live in namespace `maacdec`.

## Dependencies

- `mbase` -- assertions, logging, COM-style refcount template.
  Linked PUBLIC because public headers use `MBASE_*` macros.
  Provided by the parent; maacdec asserts the target exists.
- `maudio` -- `IAudioSource` base interface, allocator, format
  struct. Linked PUBLIC because `StreamingAacAudioSource`
  derives from `maudio::IAudioSource`. Provided by the parent.
- `libfdk-aac` (`mstorsjo/fdk-aac` v2.0.3) -- AAC decode core,
  pulled in via FetchContent inside this lib's CMakeLists.txt.
  Linked PRIVATE; consumers don't see the libfdk-aac headers.

## License caveat

libfdk-aac uses the Fraunhofer FDK AAC license: proprietary-
permissive with patent restrictions. The bundled NOTICE must
accompany binary distributions and source must be made available
to recipients. Acceptable for an internal / personal app; flag
explicitly before any production or public distribution.

## Android NDK quirks

`CMakeLists.txt` generates a tiny shim `log/log.h` at configure
time on Android and adds it to fdk-aac's PRIVATE include path.
Two reasons:
1. `libSBRdec/src/lpp_tran.cpp` includes `log/log.h` under
   `__ANDROID__`. That path is an AOSP system/core header, not
   shipped with the NDK -- a plain NDK build fails the include.
2. The same file calls `android_errorWriteLog(0x534e4554,
   "112160868")` (AOSP security-event-reporting pattern: "SNET"
   tag + AOSP issue ID) at two sites. The function is
   AOSP-internal liblog; the NDK doesn't expose it.

The shim provides both: an empty `log/log.h` plus a no-op
`static inline` definition of `android_errorWriteLog`. The
security event reporting only matters inside an AOSP build,
which has the real liblog on the link line -- on NDK we drop
the event on the floor.

If libfdk-aac is bumped past v2.0.3 in the future, check whether
this is still needed before keeping the shim.

## Threading

- `StreamingAacAudioSource::OnAudioRequested` runs on the maudio
  worker thread. The class has an internal `state_mutex_` to
  coordinate with `Seek` from any other thread.
- `IAacSampleSource::GetSampleByDecodeNo` is therefore called on
  the maudio worker thread -- if the concrete impl has main-thread
  state, the consumer must lock or use lock-free patterns.

## Commit messages

Conventional-Commits-style with the lib as the scope, e.g.
`feat(maacdec): ...`, `fix(maacdec): ...`, `perf(maacdec): ...`,
`docs(maacdec): ...`, `refactor(maacdec): ...`.
