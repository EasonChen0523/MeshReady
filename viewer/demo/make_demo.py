#!/usr/bin/env python3
"""Write viewer/demo/before.ply.

The mesh is a synthetic 6 by 5 grid of quads on a tent-shaped height field.
One interior triangle and one interior quad are missing, so the patch has two
small holes and a longer outer boundary. It is not a scan.

From the repository root, after building meshready:

  meshready viewer/demo/before.ply -o viewer/demo/after.ply \\
      --fill-holes 8 --mark-added --ascii --report viewer/demo/report.json
"""

import pathlib

CELLS_X = 6
CELLS_Y = 5
# (i, j, which): which 0 skips the first triangle, 1 the second, 2 both.
SKIPS = {(1, 1, 0), (4, 2, 2)}


def height(i, j):
    return 0.5 * min(i, CELLS_X - i, j, CELLS_Y - j)


def fmt(value):
    if value == int(value):
        return str(int(value))
    return f"{value:.1f}"


def main():
    vertices = []
    for j in range(CELLS_Y + 1):
        for i in range(CELLS_X + 1):
            vertices.append((i, j, height(i, j)))

    def index_of(i, j):
        return j * (CELLS_X + 1) + i

    def skipped(i, j, which):
        return (i, j, which) in SKIPS or (i, j, 2) in SKIPS

    faces = []
    for j in range(CELLS_Y):
        for i in range(CELLS_X):
            v00 = index_of(i, j)
            v10 = index_of(i + 1, j)
            v01 = index_of(i, j + 1)
            v11 = index_of(i + 1, j + 1)
            if not skipped(i, j, 0):
                faces.append((v00, v10, v11))
            if not skipped(i, j, 1):
                faces.append((v00, v11, v01))

    lines = [
        "ply",
        "format ascii 1.0",
        "comment synthetic 6x5 grid patch with two holes and an outer boundary",
        "comment not a scan",
        f"element vertex {len(vertices)}",
        "property float x",
        "property float y",
        "property float z",
        f"element face {len(faces)}",
        "property list uchar int vertex_indices",
        "end_header",
    ]
    for x, y, z in vertices:
        lines.append(f"{fmt(x)} {fmt(y)} {fmt(z)}")
    for a, b, c in faces:
        lines.append(f"3 {a} {b} {c}")
    lines.append("")

    destination = pathlib.Path(__file__).resolve().parent / "before.ply"
    destination.write_text("\n".join(lines), encoding="utf-8")
    print(f"wrote {destination} ({len(vertices)} vertices, {len(faces)} faces)")


if __name__ == "__main__":
    main()
