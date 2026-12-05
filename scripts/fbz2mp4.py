#!/usr/bin/env python3
"""Expand a .fbz recording made by fbrecgui on the E5 (delta-compressed RGB565 frames).

  fbz2mp4.py rec001.fbz out.mp4            encode with ffmpeg (libx264, yuv420p)
  fbz2mp4.py --scale 2 rec001.fbz out.mp4  nearest-neighbour upscale x2 (sharper on phones)
  fbz2mp4.py --raw rec001.fbz out.raw      plain RGB565LE frames, for any other tool

Only the Python standard library is needed (ffmpeg for mp4 output).

File format (little-endian uint32): 32-byte header "FBZ1", width, height, frames,
real fps x 1000, words per frame, words in the stream, 0. Then, for every frame, records
"skip, count, <count words>" until the frame has "words per frame" words. skip = words that
are equal to the previous frame (the first frame is relative to black).
"""
import argparse
import shutil
import struct
import subprocess
import sys


def read_header(data):
    if len(data) < 32:
        sys.exit("file too short")
    magic, w, h, nframes, fps1000, nw, swords, _ = struct.unpack_from("<4s7I", data, 0)
    if magic != b"FBZ1":
        sys.exit("not a .fbz file (bad magic)")
    if len(data) < 32 + swords * 4:
        print("warning: file is truncated, decoding what is there", file=sys.stderr)
    return w, h, nframes, fps1000 / 1000.0, nw, swords


def frames(data, nframes, nw, swords):
    stream = memoryview(data)[32:32 + swords * 4]
    frame = bytearray(nw * 4)
    off = 0
    for _ in range(nframes):
        pos = 0
        while pos < nw:
            skip, cnt = struct.unpack_from("<2I", stream, off)
            off += 8
            pos += skip
            n = cnt * 4
            frame[pos * 4:pos * 4 + n] = stream[off:off + n]
            off += n
            pos += cnt
        yield bytes(frame)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input")
    ap.add_argument("output")
    ap.add_argument("--raw", action="store_true", help="write raw RGB565LE frames instead of encoding")
    ap.add_argument("--scale", type=int, default=1, help="integer nearest-neighbour upscale (mp4 only)")
    ap.add_argument("--crf", type=int, default=20, help="x264 quality, lower is better (default 20)")
    a = ap.parse_args()

    with open(a.input, "rb") as f:
        data = f.read()
    w, h, nframes, fps, nw, swords = read_header(data)
    print(f"{w}x{h}, {nframes} frames, real rate {fps:.3f} fps, "
          f"{len(data) / 1048576:.1f} MB (raw would be {nframes * w * h * 2 / 1048576:.0f} MB)")

    if a.raw:
        with open(a.output, "wb") as out:
            for fr in frames(data, nframes, nw, swords):
                out.write(fr)
        print(f"ffmpeg -f rawvideo -pix_fmt rgb565le -s {w}x{h} -framerate {fps:.3f} -i {a.output} "
              f"-c:v libx264 -pix_fmt yuv420p out.mp4")
        return

    if not shutil.which("ffmpeg"):
        sys.exit("ffmpeg not found in PATH (use --raw to get the raw frames)")
    cmd = ["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb565le",
           "-s", f"{w}x{h}", "-framerate", f"{fps:.3f}", "-i", "-"]
    if a.scale > 1:
        cmd += ["-vf", f"scale=iw*{a.scale}:ih*{a.scale}:flags=neighbor"]
    cmd += ["-c:v", "libx264", "-crf", str(a.crf), "-pix_fmt", "yuv420p", a.output]
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    try:
        for fr in frames(data, nframes, nw, swords):
            p.stdin.write(fr)
    except BrokenPipeError:
        pass
    finally:
        try:
            p.stdin.close()
        except BrokenPipeError:
            pass
    sys.exit(p.wait())


if __name__ == "__main__":
    main()
