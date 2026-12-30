#!/usr/bin/env python3
"""Makes mainline/initramfs/face_table.h, what faces look like for mainline/initramfs/faces.h, from a file of OpenCV: face_table.py lbpcascade_frontalface.xml > mainline/initramfs/face_table.h
The file is https://raw.githubusercontent.com/opencv/opencv/3.4/data/lbpcascades/lbpcascade_frontalface.xml. OpenCV 3.4 has the 3-clause BSD licence, which the table keeps."""
import sys
import xml.etree.ElementTree as X

LICENCE = """/*
 * What a face looks like: made by tools/face_table.py from data/lbpcascades/lbpcascade_frontalface.xml of OpenCV 3.4, whose licence is this:
 *
 * Copyright (C) 2000-2022, Intel Corporation, all rights reserved. Copyright (C) 2009-2011, Willow Garage Inc., all rights reserved. Copyright (C) 2009-2016, NVIDIA Corporation, all rights reserved.
 * Copyright (C) 2010-2013, Advanced Micro Devices, Inc., all rights reserved. Copyright (C) 2015-2023, OpenCV Foundation, all rights reserved. Copyright (C) 2015-2016, Itseez Inc., all rights reserved.
 * Copyright (C) 2019-2023, Xperience AI, all rights reserved. Third party copyrights are property of their respective owners.
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:
 *   * Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.
 *   * Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.
 *   * Neither the names of the copyright holders nor the names of the contributors may be used to endorse or promote products derived from this software without specific prior written permission.
 * This software is provided by the copyright holders and contributors "as is" and any express or implied warranties, including, but not limited to, the implied warranties of merchantability and fitness for a
 * particular purpose are disclaimed. In no event shall copyright holders or contributors be liable for any direct, indirect, incidental, special, exemplary, or consequential damages (including, but not limited to,
 * procurement of substitute goods or services; loss of use, data, or profits; or business interruption) however caused and on any theory of liability, whether in contract, strict liability, or tort (including
 * negligence or otherwise) arising in any way out of the use of this software, even if advised of the possibility of such damage.
 */
"""
ONE = 4096  # of the votes


def main():
    top = X.parse(sys.argv[1]).getroot().find("cascade")
    places = [[int(v) for v in f.find("rect").text.split()] for f in top.find("features")]
    stages = [(float(s.find("stageThreshold").text), [(w.find("internalNodes").text.split(), [float(v) for v in w.find("leafValues").text.split()]) for w in s.find("weakClassifiers")]) for s in top.find("stages")]
    print(LICENCE + f"#pragma once\n#define FACE_SIZE\t{top.find('width').text}\t/* points across and down */\n")
    print("/* A step: so many looks, and the sum of their votes that a face reaches */\nstatic const struct { short looks, least; } face_steps[] = {")
    print("\t" + ", ".join(f"{{ {len(w)}, {int(t * ONE) - 1} }}" for t, w in stages) + ",\n};\n")
    print("/* A look: nine fields of w x h points, the first at x, y. The eight outer ones are brighter than the middle or not, that makes a number from 0 to 255. If its bit is set in \"like\" the vote is yes, else no. */")
    print("static const struct { unsigned char x, y, w, h; short yes, no; unsigned int like[8]; } face_looks[] = {")
    for _, weak in stages:
        for node, leaf in weak:
            print("\t{ " + ", ".join(map(str, places[int(node[2])] + [round(v * ONE) for v in leaf])) + ", { " + ", ".join(f"0x{int(v) & 0xffffffff:08x}" for v in node[3:]) + " } },")
    print("};")


main()
