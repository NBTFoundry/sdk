/* SPDX-License-Identifier: MPL-2.0 */
/* The clip video-probe plays, in the program (built from the SDK's root):
 * ffmpeg's avsynctest, a flash and a beep together each second, 2 s;
 * tests/data/avsync-800x480.h264 (x264 Constrained Baseline, 30 pictures a
 * second, an IDR picture every 30, access unit delimiters) and
 * tests/data/avsync-48k-mono.s16 (48 kHz mono S16LE). */
__asm__(".section .rodata\n"
        ".global nbt_video_clip\n"
        ".global nbt_video_clip_end\n"
        ".global nbt_audio_clip\n"
        ".global nbt_audio_clip_end\n"
        ".balign 4\n"
        "nbt_video_clip:\n"
        ".incbin \"tests/data/avsync-800x480.h264\"\n"
        "nbt_video_clip_end:\n"
        ".balign 4\n"
        "nbt_audio_clip:\n"
        ".incbin \"tests/data/avsync-48k-mono.s16\"\n"
        "nbt_audio_clip_end:\n"
        ".previous\n");
