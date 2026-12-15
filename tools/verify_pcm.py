"""Compare aplay+ output through ALSA's file plugin against signed PCM."""
import ctypes as C
from ctypes.util import find_library
import os
from pathlib import Path
import random
import subprocess
import tempfile
import wave
import struct
import math


def encode_flac(path, bits, samples):
    lib = C.CDLL(find_library("FLAC") or "libFLAC.so")
    lib.FLAC__stream_encoder_new.restype = C.c_void_p
    enc = C.c_void_p(lib.FLAC__stream_encoder_new())
    assert enc
    try:
        assert lib.FLAC__stream_encoder_set_channels(enc, 2)
        assert lib.FLAC__stream_encoder_set_sample_rate(enc, 44100)
        assert lib.FLAC__stream_encoder_set_bits_per_sample(enc, bits)
        assert lib.FLAC__stream_encoder_init_file(enc, os.fsencode(path), None, None) == 0
        buf = (C.c_int32 * len(samples))(*samples)
        assert lib.FLAC__stream_encoder_process_interleaved(enc, buf, len(samples) // 2)
        assert lib.FLAC__stream_encoder_finish(enc)
    finally:
        lib.FLAC__stream_encoder_delete(enc)


def playback(folder, config, capture, *options):
    proc = subprocess.run(["./aplay+", "-d", "capture", *options, str(folder)],
                          input=b"", capture_output=True, timeout=15,
                          env=dict(os.environ, ALSA_CONFIG_PATH=str(config)))
    if proc.returncode or not capture.exists():
        raise RuntimeError(proc.stderr[-500:])
    out = capture.read_bytes()
    capture.unlink()
    return out


with tempfile.TemporaryDirectory() as td:
    root = Path(td)
    config = root / "asound.conf"
    capture = root / "out.raw"
    config.write_text('pcm.silent { type null }\n'
                      f'pcm.capture {{ type file slave.pcm "silent" file "{capture}" format "raw" }}\n')
    for bits in (16, 24, 32):
        rng = random.Random(13)
        top = 1 << (bits - 1)
        samples = [-top, top-1, 0, -1, 1, -234, 123, 0]
        samples.extend(rng.randrange(-top, top) for _ in range(8194))
        data = b"".join(v.to_bytes(bits//8, "little", signed=True) for v in samples)
        for ext in ("wav", "flac"):
            folder = root / f"{bits}-{ext}"
            folder.mkdir()
            if ext == "wav":
                with wave.open(str(folder / "test.wav"), "wb") as w:
                    w.setparams((2, bits//8, 44100, 0, "NONE", ""))
                    w.writeframes(data)
            else:
                encode_flac(folder / "test.flac", bits, samples)
            out = playback(folder, config, capture)
            assert out == data, (ext, bits, len(data), len(out), proc.stderr[-500:])
            assert playback(folder, config, capture, "-I") == data
            print(f"{ext} {bits}: {len(data)} bytes identical")

    # Nonzero padding must never reach the DAC. Include a partial SIMD block.
    for bits, valid in ((16, 12), (24, 20), (32, 24), (32, 31), (32, 32)):
        folder = root / f"ext-{bits}-{valid}"
        folder.mkdir()
        width = bits // 8
        pad = bits - valid
        rng = random.Random(valid)
        words = [0, (1 << bits)-1, 1 << (bits-1), (1 << (bits-1))-1]
        words += [rng.getrandbits(bits) for _ in range(8194)]
        raw = b"".join(x.to_bytes(width, "little") for x in words)
        expected = b"".join(((x >> pad) << pad).to_bytes(width, "little") for x in words)
        fmt = struct.pack("<HHIIHHHHII", 65534, 2, 48000, 96000*width,
                          2*width, bits, 22, valid, 3, 1) + bytes.fromhex("00001000800000aa00389b71")
        riff = b"WAVEfmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(raw)) + raw
        (folder / "test.wav").write_bytes(b"RIFF" + struct.pack("<I", len(riff)) + riff)
        assert playback(folder, config, capture) == expected, (bits, valid)
        print(f"WAV {valid} in {bits}: all valid bits preserved")

    # Include sub-16-bit signals, full-scale transients and values that
    # would lose the least significant bits in a double -> float detour.
    for bits, code in ((32, "f"), (64, "d")):
        folder = root / f"float-{bits}"
        folder.mkdir()
        samples = [0., -1., 1., -1.25, 1.25, 2**-30, -2**-30, 0.5 + 2**-29] * 257
        raw = struct.pack(f"<{len(samples)}{code}", *samples)
        size = bits // 4
        fmt = struct.pack("<HHIIHH", 3, 2, 48000, 48000 * size, size, bits)
        riff = b"WAVEfmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(raw)) + raw
        (folder / "test.wav").write_bytes(b"RIFF" + struct.pack("<I", len(riff)) + riff)
        expected = [max(-2**31, min(2**31-1, math.floor(x * 2**31 + 0.5)))
                    for (x,) in struct.iter_unpack("<" + code, raw)]
        assert playback(folder, config, capture) == struct.pack(f"<{len(expected)}i", *expected)
        print(f"float WAV {bits}: S32 quantization matches reference")

    # Peaks after processing must not drop or append frames, even for
    # tracks shorter than the look-ahead or ending in a partial block.
    for frames in (1, 511, 512, 575, 576, 577, 1024, 4099):
        folder = root / f"peak-{frames}"
        folder.mkdir()
        values = [v for i in range(frames) for v in
                  ((1.4 if i == frames-1 else 0.125), (-0.7 if i == frames-1 else -0.0625))]
        raw = struct.pack(f"<{len(values)}d", *values)
        fmt = struct.pack("<HHIIHH", 3, 2, 48000, 48000 * 16, 16, 64)
        riff = b"WAVEfmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(raw)) + raw
        (folder / "peak.wav").write_bytes(b"RIFF" + struct.pack("<I", len(riff)) + riff)
        out = playback(folder, config, capture, "-I")
        assert len(out) == frames * 8
        for left, right in struct.iter_unpack("<ii", out):
            assert 0 < left < 2**31 - 1 and abs(left + 2*right) <= 1
        assert left > 0.9 * 2**31
        if frames > 2000:
            assert struct.unpack_from("<i", out)[0] == 2**28
    print("Peak protection: stereo ratio and frame counts OK")
