"""Turns a binary file into a C++ header: embed.py input output name"""
import sys
data = open(sys.argv[1], "rb").read()
import os
os.makedirs(os.path.dirname(sys.argv[2]), exist_ok=True)
with open(sys.argv[2], "w") as f:
    f.write(f"#pragma once\ninline const unsigned char {sys.argv[3]}[] = {{\n")
    for i in range(0, len(data), 24):
        f.write(",".join(map(str, data[i:i + 24])) + ",\n")
    f.write(f"}};\ninline const unsigned {sys.argv[3]}_size = {len(data)};\n")
