#!/usr/bin/env python3
"""Writes the tiny stand-in models the vision module is tested with.

For regrowing fixtures only, like the other scripts here; Python is allowed in
this directory and nowhere else. `make test` must not download anything, so the
real models are tested only when MOLE_TEST_MODELS names a directory holding them.
Everything else -- loading, the boundary, the post-processing -- is exercised on
graphs of a few hundred bytes whose answers are known by construction:

  ppocr/det.onnx     the probability map is how dark each pixel is:
                     sigmoid(-4 * mean over channels of the normalised input),
                     about 1 on black and about 0 on white
  ppocr/rec.onnx     one step per 8 columns, as dark as the darkest pixel in
                     it; a dark step is class 1 ("x"), a light one class 0
                     (blank), so a black bar reads "x"
  ppocr/rec.yml      a dictionary of one entry, "x"
  siglip2/vision.onnx  the mean of each channel times a fixed 3 x 4 matrix
  siglip2/text.onnx    the 64 token ids, as floats, times a fixed 64 x 4 matrix
  siglip2/tokenizer.model  a SentencePiece model of a dozen pieces and the 256
                     byte pieces, enough to exercise merging and byte fallback
  expected.json      what the two siglip2 graphs answer for known inputs, run
                     through ONNX Runtime here, and the ids the tokenizer gives

Usage:
  make_tiny_fixtures.py OUT_DIR            the tiny fixtures (tests/data/vision/tiny)
  make_tiny_fixtures.py --gemma TOKENIZER_JSON QUERIES_JSON OUT_JSON
                                            the ids the real SigLIP 2 tokenizer gives,
                                            for the real-model test
"""

import json
import os
import struct
import sys

import numpy as np
import onnx
import onnxruntime as ort
from onnx import TensorProto, helper, numpy_helper

sys.path.insert(0, os.path.dirname(__file__))
from check_gemma_tokenizer import Gemma  # noqa: E402

OPSET = [helper.make_opsetid("", 13)]

VISION_WEIGHTS = np.array([[1.0, 0.0, 2.0, -1.0], [0.0, 1.0, -1.0, 0.5], [0.5, -0.5, 1.0, 1.0]], dtype=np.float32)
TEXT_WEIGHTS = np.array([[((i + 1) * (j + 2)) % 7 - 3 for j in range(4)] for i in range(64)], dtype=np.float32)


def save(graph, path):
    model = helper.make_model(graph, opset_imports=OPSET, producer_name="mole-tiny-fixtures")
    model.ir_version = 8
    onnx.checker.check_model(model)
    onnx.save(model, path)


def detection():
    x = helper.make_tensor_value_info("x", TensorProto.FLOAT, [1, 3, "h", "w"])
    y = helper.make_tensor_value_info("fetch_name_0", TensorProto.FLOAT, [1, 1, "h", "w"])
    nodes = [
        helper.make_node("ReduceMean", ["x"], ["mean"], axes=[1], keepdims=1),
        helper.make_node("Mul", ["mean", "minus_four"], ["scaled"]),
        helper.make_node("Sigmoid", ["scaled"], ["fetch_name_0"]),
    ]
    init = [numpy_helper.from_array(np.array(-4.0, dtype=np.float32), "minus_four")]
    return helper.make_graph(nodes, "tiny-ppocr-det", [x], [y], init)


def recognition():
    x = helper.make_tensor_value_info("x", TensorProto.FLOAT, [1, 3, 48, "w"])
    y = helper.make_tensor_value_info("fetch_name_0", TensorProto.FLOAT, [1, "t", 3])
    nodes = [
        helper.make_node("ReduceMean", ["x"], ["mean"], axes=[1], keepdims=1),  # [1,1,48,w]
        # The darkest pixel of each 48 x 8 window, so a bar of ink anywhere in the
        # height of the line darkens its step: -max(-v).
        helper.make_node("Neg", ["mean"], ["negated"]),
        helper.make_node("MaxPool", ["negated"], ["peaks"], kernel_shape=[48, 8], strides=[48, 8]),  # [1,1,1,t]
        helper.make_node("Neg", ["peaks"], ["pooled"]),
        helper.make_node("Transpose", ["pooled"], ["steps"], perm=[0, 3, 1, 2]),  # [1,t,1,1]
        helper.make_node("Squeeze", ["steps", "last"], ["v"]),  # [1,t,1]
        helper.make_node("Mul", ["v", "four"], ["blank"]),
        helper.make_node("Mul", ["v", "minus_four"], ["mark"]),
        helper.make_node("Mul", ["v", "zero"], ["nothing"]),
        helper.make_node("Add", ["nothing", "minus_twenty"], ["space"]),
        helper.make_node("Concat", ["blank", "mark", "space"], ["logits"], axis=2),
        helper.make_node("Softmax", ["logits"], ["fetch_name_0"], axis=2),
    ]
    init = [
        numpy_helper.from_array(np.array([3], dtype=np.int64), "last"),
        numpy_helper.from_array(np.array(4.0, dtype=np.float32), "four"),
        numpy_helper.from_array(np.array(-4.0, dtype=np.float32), "minus_four"),
        numpy_helper.from_array(np.array(0.0, dtype=np.float32), "zero"),
        numpy_helper.from_array(np.array(-20.0, dtype=np.float32), "minus_twenty"),
    ]
    return helper.make_graph(nodes, "tiny-ppocr-rec", [x], [y], init)


def vision():
    x = helper.make_tensor_value_info("pixel_values", TensorProto.FLOAT, [1, 3, 224, 224])
    y = helper.make_tensor_value_info("pooler_output", TensorProto.FLOAT, [1, 4])
    nodes = [
        helper.make_node("GlobalAveragePool", ["pixel_values"], ["pooled"]),
        helper.make_node("Flatten", ["pooled"], ["flat"], axis=1),
        helper.make_node("MatMul", ["flat", "weights"], ["pooler_output"]),
    ]
    return helper.make_graph(nodes, "tiny-siglip2-vision", [x], [y],
                             [numpy_helper.from_array(VISION_WEIGHTS, "weights")])


def text():
    x = helper.make_tensor_value_info("input_ids", TensorProto.INT64, [1, 64])
    y = helper.make_tensor_value_info("pooler_output", TensorProto.FLOAT, [1, 4])
    nodes = [
        helper.make_node("Cast", ["input_ids"], ["ids"], to=TensorProto.FLOAT),
        helper.make_node("MatMul", ["ids", "weights"], ["pooler_output"]),
    ]
    return helper.make_graph(nodes, "tiny-siglip2-text", [x], [y], [numpy_helper.from_array(TEXT_WEIGHTS, "weights")])


def varint(n):
    out = bytearray()
    while True:
        byte = n & 0x7F
        n >>= 7
        out.append(byte | (0x80 if n else 0))
        if not n:
            return bytes(out)


def piece(text, score, kind):
    body = b"\x0a" + varint(len(text.encode())) + text.encode()
    body += b"\x15" + struct.pack("<f", score)
    body += b"\x18" + varint(kind)
    return b"\x0a" + varint(len(body)) + body


def tokenizer():
    # Control and unknown first, as Gemma's model has them; then normal pieces
    # with scores that make merging order matter; then the 256 byte pieces.
    pieces = [("<pad>", 0.0, 3), ("<eos>", 0.0, 3), ("<bos>", 0.0, 3), ("<unk>", 0.0, 2)]
    normal = [("▁", -1.0), ("a", -2.0), ("b", -2.0), ("c", -2.0), ("ł", -2.0), ("ab", -1.5), ("bc", -0.5),
              ("abc", -0.4), ("▁a", -1.2), ("ż", -3.0), ("ó", -3.0)]
    pieces += [(t, s, 1) for t, s in normal]
    pieces += [(f"<0x{b:02X}>", 0.0, 6) for b in range(256)]
    # A trainer spec, as field 2, so the reader has a field to step over.
    model = b"".join(piece(t, s, k) for t, s, k in pieces) + b"\x12\x04\x08\x01\x10\x02"
    return model


def main():
    if sys.argv[1] == "--gemma":
        gemma = Gemma(sys.argv[2].replace("tokenizer.json", "tokenizer.model"))
        strings = []
        for entry in json.load(open(sys.argv[3], encoding="utf-8")).values():
            strings.extend(entry.values())
        strings += ["Zażółć gęślą jaźń", "emoji 🐕 and CJK 北京", "", "x" * 200, "Straße im Winter, Größe 42"]
        json.dump({s: gemma.encode(s) for s in strings}, open(sys.argv[4], "w", encoding="utf-8"),
                  ensure_ascii=False, indent=0)
        return

    out = sys.argv[1]
    os.makedirs(os.path.join(out, "ppocr"), exist_ok=True)
    os.makedirs(os.path.join(out, "siglip2"), exist_ok=True)
    save(detection(), os.path.join(out, "ppocr", "det.onnx"))
    save(recognition(), os.path.join(out, "ppocr", "rec.onnx"))
    with open(os.path.join(out, "ppocr", "rec.yml"), "w", encoding="utf-8") as f:
        f.write("Global:\n  model_name: tiny\nPostProcess:\n  name: CTCLabelDecode\n  character_dict:\n  - x\n")
    save(vision(), os.path.join(out, "siglip2", "vision.onnx"))
    save(text(), os.path.join(out, "siglip2", "text.onnx"))
    model = tokenizer()
    path = os.path.join(out, "siglip2", "tokenizer.model")
    with open(path, "wb") as f:
        f.write(model)

    gemma = Gemma(path)
    strings = ["abc", "a bc", "Abc ab", "łódź", "ż", "", "a" * 70]
    ids = {s: gemma.encode(s) for s in strings}

    options = ort.SessionOptions()
    options.log_severity_level = 3
    v = ort.InferenceSession(os.path.join(out, "siglip2", "vision.onnx"), options)
    t = ort.InferenceSession(os.path.join(out, "siglip2", "text.onnx"), options)
    colours = {"black": (0, 0, 0), "white": (255, 255, 255), "red": (255, 0, 0), "teal": (0, 128, 128)}
    images = {}
    for name, rgb in colours.items():
        x = np.empty((1, 3, 224, 224), dtype=np.float32)
        for c in range(3):
            x[0, c] = (rgb[c] / 255.0 - 0.5) / 0.5
        raw = v.run(["pooler_output"], {"pixel_values": x})[0][0]
        images[name] = {"rgb": rgb, "vector": (raw / np.linalg.norm(raw)).tolist()}
    texts = {}
    for s, i in ids.items():
        raw = t.run(["pooler_output"], {"input_ids": np.array([i], dtype=np.int64)})[0][0]
        texts[s] = (raw / np.linalg.norm(raw)).tolist()
    json.dump({"tokens": ids, "images": images, "texts": texts},
              open(os.path.join(out, "expected.json"), "w", encoding="utf-8"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
