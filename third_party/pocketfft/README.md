# pocketfft (header-only C++)

`pocketfft_hdronly.h` and `LICENSE.md` copied unchanged from
https://github.com/mreineck/pocketfft, branch `cpp`, commit
`4d865cba24359b05b37da4e75aee24498c3b78e7`. BSD-3-Clause.

Used by the Compose spectrogram (`src/sys/audio/compose_audio_analysis.cpp`), which
compiles it with `POCKETFFT_NO_MULTITHREADING`: the analysis already runs on its own
background worker.
