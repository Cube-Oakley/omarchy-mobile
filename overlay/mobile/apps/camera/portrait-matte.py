#!/usr/bin/env python3
"""Portrait mode's matte: how much of each pixel is the person, from MODNet
(Apache-2.0, ONNX) on ONNX Runtime. The camera engine writes "WIDTH HEIGHT\\n"
and the picture's RGB bytes to standard input (sides multiples of 32, the
shorter about 512); this answers WIDTH x HEIGHT bytes, 0 background to 255
person.

  portrait-matte.py MODEL
"""
import sys

import numpy as np
import onnxruntime


def main():
    session = onnxruntime.InferenceSession(sys.argv[1], providers=["CPUExecutionProvider"])
    header = sys.stdin.buffer.readline().split()
    width, height = int(header[0]), int(header[1])
    if not (32 <= width <= 2048 and 32 <= height <= 2048 and width % 32 == 0 and height % 32 == 0):
        raise SystemExit("unsupported size")
    pixels = sys.stdin.buffer.read(width * height * 3)
    if len(pixels) != width * height * 3:
        raise SystemExit("incomplete picture")
    image = np.frombuffer(pixels, dtype=np.uint8).reshape(height, width, 3).astype(np.float32)
    # MODNet's preprocessing: 0..1, then centred on 0.5 (mean 0.5, std 0.5)
    x = ((image / 255.0 - 0.5) / 0.5).transpose(2, 0, 1)[np.newaxis]
    matte = session.run(None, {session.get_inputs()[0].name: x})[0][0, 0]
    sys.stdout.buffer.write((np.clip(matte, 0, 1) * 255 + 0.5).astype(np.uint8).tobytes())


if __name__ == "__main__":
    main()
