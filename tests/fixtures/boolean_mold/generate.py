#!/usr/bin/env python3
"""Generate the self-authored Boolean mold regression using only the standard library."""

import argparse
import json
import math
from collections import Counter
from pathlib import Path


SECTORS = 32
ASPECT = 0.75
PROFILE = [(6.0, 10.0), (14.0, 18.0), (24.0, 22.0), (36.0, 24.0)]


def ring(z, radius=None):
    points = []
    for index in range(SECTORS):
        angle = 2.0 * math.pi * index / SECTORS
        x, y = math.cos(angle), math.sin(angle)
        if radius is None:
            scale = 40.0 / max(abs(x), abs(y))
            point = (scale * x, scale * y, z)
        else:
            point = (radius * x, ASPECT * radius * y, z)
        points.append(tuple(0.0 if abs(value) < 1e-10 else round(value, 9) for value in point))
    return points


def strip(first, second):
    faces = []
    for index in range(SECTORS):
        following = (index + 1) % SECTORS
        faces.extend([(first[index], first[following], second[following]),
                      (first[index], second[following], second[index])])
    return faces


def cap(points, upward):
    center = (0.0, 0.0, points[0][2])
    return [(center, points[index], points[(index + 1) % SECTORS]) if upward else
            (center, points[(index + 1) % SECTORS], points[index]) for index in range(SECTORS)]


def mold():
    bottom, top = ring(0.0), ring(36.0)
    pocket = [ring(z, radius) for z, radius in reversed(PROFILE)]
    faces = cap(bottom, False) + strip(bottom, top) + strip(top, pocket[0])
    for first, second in zip(pocket, pocket[1:]):
        faces.extend(strip(first, second))
    return faces + cap(pocket[-1], True)


def cavity():
    levels = [ring(z, radius) for z, radius in PROFILE[:-1]]
    faces = cap(levels[0], False)
    for first, second in zip(levels, levels[1:]):
        faces.extend(strip(first, second))
    return faces + cap(levels[-1], True)


def blank():
    vertices = [(x, y, z) for z in (3.0, 24.0) for y in (-25.0, 25.0) for x in (-25.0, 25.0)]
    indices = [(0, 2, 3), (0, 3, 1), (4, 5, 7), (4, 7, 6),
               (0, 1, 5), (0, 5, 4), (2, 6, 7), (2, 7, 3),
               (0, 4, 6), (0, 6, 2), (1, 3, 7), (1, 7, 5)]
    return [tuple(vertices[index] for index in triangle) for triangle in indices]


def cross(first, second):
    return (first[1] * second[2] - first[2] * second[1],
            first[2] * second[0] - first[0] * second[2],
            first[0] * second[1] - first[1] * second[0])


def normal(triangle):
    a, b, c = triangle
    vector = cross(tuple(b[i] - a[i] for i in range(3)), tuple(c[i] - a[i] for i in range(3)))
    length = math.sqrt(sum(value * value for value in vector))
    assert length > 0, "Degenerate fixture triangle"
    return tuple(value / length for value in vector)


def validate(faces, expected_volume):
    edges = Counter()
    for triangle in faces:
        normal(triangle)
        for first, second in zip(triangle, triangle[1:] + triangle[:1]):
            edges[(first, second)] += 1
    assert all(count == 1 and edges[(second, first)] == 1 for (first, second), count in edges.items())
    vertices = {point for triangle in faces for point in triangle}
    assert len(vertices) - len(edges) // 2 + len(faces) == 2, "Fixture must be one closed genus-zero surface"
    signed_volume = sum(sum(a[i] * cross(b, c)[i] for i in range(3)) / 6.0 for a, b, c in faces)
    assert math.isclose(signed_volume, expected_volume, rel_tol=1e-9), (signed_volume, expected_volume)
    return {"vertices": len(vertices), "triangles": len(faces), "volume_mm3": expected_volume}


def stl(name, faces):
    lines = ["solid " + name]
    for triangle in faces:
        lines.append("  facet normal " + " ".join(f"{value:.9f}" for value in normal(triangle)))
        lines.append("    outer loop")
        for point in triangle:
            lines.append("      vertex " + " ".join(f"{value:.9f}" for value in point))
        lines.extend(["    endloop", "  endfacet"])
    return "\n".join(lines + ["endsolid " + name, ""])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check committed fixtures without rewriting them")
    args = parser.parse_args()
    factor = ASPECT * SECTORS * math.sin(2.0 * math.pi / SECTORS) / 2.0
    segment_volumes = [factor * (z1 - z0) * (r0 * r0 + r0 * r1 + r1 * r1) / 3.0
                       for (z0, r0), (z1, r1) in zip(PROFILE, PROFILE[1:])]
    volumes = {"mold": 80.0 * 80.0 * 36.0 - sum(segment_volumes),
               "blank": 50.0 * 50.0 * 21.0, "expected_cavity": sum(segment_volumes[:-1])}
    fixtures = {"mold": mold(), "blank": blank(), "expected_cavity": cavity()}
    metadata = {"units": "mm", "sectors": SECTORS, "y_to_x_radius": ASPECT,
                "pocket_z_radius": PROFILE, "expected_bounds_mm": [[-22.0, -16.5, 6.0], [22.0, 16.5, 24.0]],
                "meshes": {name: validate(faces, volumes[name]) for name, faces in fixtures.items()}}
    outputs = {name + ".stl": stl(name, faces) for name, faces in fixtures.items()}
    outputs["expected.json"] = json.dumps(metadata, indent=4) + "\n"
    directory = Path(__file__).resolve().parent
    for name, content in outputs.items():
        path = directory / name
        if args.check:
            if not path.exists() or path.read_text() != content:
                raise SystemExit(f"Fixture differs: {path}")
        else:
            path.write_text(content)
    print("Boolean mold fixtures verified" if args.check else "Boolean mold fixtures generated")


if __name__ == "__main__":
    main()
