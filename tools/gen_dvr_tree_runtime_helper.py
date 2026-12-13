#!/usr/bin/env python3
"""Extract the exact production helper for independent private-BCH tests."""
from pathlib import Path
import argparse

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("output",type=Path)
    args=ap.parse_args()
    src=(Path(__file__).resolve().parents[1]/"native/runtime/neighbour_terrain.c").read_text()
    start=src.index("static uint32_t uf_find(")
    end=src.index("static int clip_to_square(",start)
    helper=src[start:end]
    assert "static int nt_clip_tree(" in helper
    args.output.write_text(helper,encoding="utf-8")

if __name__=="__main__":main()
