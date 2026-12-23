# Vendored: miniaudio

Upstream: https://github.com/mackron/miniaudio
Version: 0.11.26, tag `0.11.26`, commit `877ea4a7c2601c7b0f2a44e83dfac42e6470fea6`
SHA-256 of the tagged `miniaudio.h`: `6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e`
Vendored file: `lib/miniaudio.h`, the tagged file plus the one patch below.

## RE-MOCT patch: the Xing/Info header guard

In `ma_dr_mp3_init_internal`, where the first MP3 frame is searched for an encoder header.
Seven lines, marked `RE-MOCT patch` in the file:

- the assert that `frame_bytes > 0` is removed;
- `if (firstFrameInfo.frame_bytes <= MA_DR_MP3_HDR_SIZE) goto skip_xing_detection;`
- the `skip_xing_detection:` label after the block.

A first frame reported as empty makes `frame_bytes - MA_DR_MP3_HDR_SIZE` wrap around, and
the header search then reads far outside the buffer. This was seen as a crash on MP3 files
carrying both an ID3v2 and an ID3v1 tag. Upstream still has only the assert, which release
builds do not contain, so the guard stays. It changes nothing for files that decoded before.

## Updating

1. Take a tagged release, never `dev`.
2. Apply the patch, update this file, and run `vendored_audio_test`: it fails when the guard
   is missing and checks the decoders on generated files.
3. Compare `diff <upstream tagged file> lib/miniaudio.h` with the patch above.
4. Real devices are not covered by any test. Play something, unplug the device while it
   plays, and switch the output with Shift+X.
