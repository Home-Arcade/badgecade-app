#!/bin/sh
# The HOME Menu banner sound (meta/banner.wav) from meta/banner-sound-source.wav: starts at
# once (the source has 0.2 s of silence first), and the last note rings out with a soft echo
# and fades away instead of being cut off. HOME Menu plays about 3 seconds at most.
set -e
cd "$(dirname "$0")/.."
ffmpeg -hide_banner -loglevel error -y -i meta/banner-sound-source.wav -af "\
silenceremove=start_periods=1:start_threshold=-50dB,\
afade=t=in:d=0.01,\
apad=pad_dur=1,\
aecho=1.0:0.85:130|260|390:0.35|0.2|0.1,\
atrim=0:2.95,\
afade=t=out:st=2.3:d=0.65" \
  -ar 22050 -ac 2 -c:a pcm_s16le meta/banner.wav
ffprobe -hide_banner -v error -show_entries format=duration -of csv=p=0 meta/banner.wav
