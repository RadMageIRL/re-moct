# Vendored: miniaudio

Upstream: https://github.com/mackron/miniaudio
Version: 0.11.26, tag `0.11.26`, commit `877ea4a7c2601c7b0f2a44e83dfac42e6470fea6`
SHA-256 of the tagged `miniaudio.h`: `6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e`
Vendored file: `lib/miniaudio.h`, the tagged file plus the three patches below.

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

## RE-MOCT patch: 64-bit file positions

In `ma_dr_wav__on_tell_stdio`, `ma_dr_flac__on_tell_stdio`, `ma_dr_mp3__on_tell_stdio`,
`ma_default_vfs_seek__stdio` and `ma_default_vfs_tell__stdio`, marked `RE-MOCT patch` in the file:
`_ftelli64` and `_fseeki64` on Windows with every compiler, `ftello` and `fseeko` elsewhere.

Upstream uses `ftell`, whose `long` has 32 bits with MinGW and on 32-bit Linux. In a file larger
than 2 GB the size of the file then came out as -1, so tags at the end of an MP3 file were not
kept apart from the audio.

## RE-MOCT patch: an output device that can not be opened again (WASAPI)

Backport of upstream commit `acde317` (issue 1194, https://github.com/mackron/miniaudio/issues/1194),
which is not in a release yet. Windows only, each place marked `upstream acde317`:

- `OnDeviceStateChanged` and `OnDefaultDeviceChanged` no longer start a device whose reroute
  failed, and it stays marked as detached, so that the next change of device tries again;
- starting, stopping, reading and writing check that there is a client at all.

Before, unplugging a device or changing the default output while Windows could not open the
new one ended in a call through a null pointer. `wasapi_reroute_test` covers it without a
device. Drop the patch with the first release that contains the commit.

## Updating

1. Take a tagged release, never `dev`.
2. Apply the patches, update this file, and run `vendored_audio_test`: it fails when the guard
   is missing and checks the decoders on generated files.
   On Windows `wasapi_reroute_test` does the same for the patch on devices.
3. Compare `diff <upstream tagged file> lib/miniaudio.h` with the patches above.
4. Real devices are not covered by any test. Play something, unplug the device while it
   plays, and switch the output with Shift+X.
