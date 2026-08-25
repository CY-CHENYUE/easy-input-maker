# Embedded music assets

The three Ogg Opus files in this directory are embedded into the EasyInput V2.0 factory application image when `EASY_INPUT_MUSIC_PLAYER=ON`.

## Authorization

On 2026-08-26, the contributor who supplied these source recordings confirmed that they hold the right to redistribute all three tracks publicly and explicitly authorized their inclusion in the public `CY-CHENYUE/easy-input-maker` repository and the firmware built from it.

This records the contributor's rights representation and permission; the project has not independently verified authorship or the underlying chain of title. The permission recorded here covers public redistribution with this project. It does not assert that the files are project-owned or grant a separate license for unrelated standalone reuse.

## Source and encoded fingerprints

Only the encoded `.ogg` files are checked in. Local source paths are intentionally not recorded.

| Embedded file | Track title | Source MP3 SHA-256 | Encoded Ogg SHA-256 |
| --- | --- | --- | --- |
| `song1.ogg` | Apip Proton Warrior | `8cad97055e9b71c91ee97bc431ad61fe85e3432cebcc7f9b5cb667e8c96b9b2c` | `90112cce546999b3fc92728a3244c5510e5e6c6c409776fafaa497a0439f91f8` |
| `song2.ogg` | 城北快乐老登 | `22d86ef29d1cd1b0056e81bb641c9330a88f3511754e499551a7eba2a075f31f` | `67acdd9425b28e141900d567aab6b19bc7c02190dfba51cd5d2d258df8914016` |
| `song3.ogg` | Water Curtain Ascension | `221e18be85c4e20f480fecd2a9050b38aa613dc68bc4b24e3a9a7fb5a3ee05b4` | `9651aac15d8867c653ab560f98a6a7772fe12add91105e0ad8d984f61756ddf5` |

## Conversion record

- Tool: FFmpeg 9.0.1 release essentials build, used locally and not vendored;
- Container/codec: Ogg Opus;
- Output: 48 kHz, mono, 20 ms packets;
- Encoder profile: approximately 20 kbit/s constrained VBR, `application=audio`;
- Firmware decoder output: signed 16-bit mono PCM at 48 kHz.

| Embedded file | Duration | Size | Measured average bitrate |
| --- | ---: | ---: | ---: |
| `song1.ogg` | 110.246 s | 290,419 bytes | 21,074 bit/s |
| `song2.ogg` | 164.286 s | 432,947 bytes | 21,082 bit/s |
| `song3.ogg` | 197.020 s | 517,817 bytes | 21,025 bit/s |

The host `ogg_packet_reader_tests` validates the checked-in streams and their 20 ms Opus packet duration. Replacing any song requires updating this record, rerunning the host tests, rebuilding the firmware, checking the 3 MB application partition budget, and confirming redistribution rights for the replacement.
