"""Reduce the wave atlases to a small buoyancy field for the With simulation."""
from pathlib import Path
from subprocess import check_output


def frames(prefix, per, rows):
    for start in range(0, 104, per):
        path = f"resources/{prefix}{start // per:02}.webp"
        ppm = check_output(["dwebp", "-quiet", path, "-ppm", "-o", "-"])
        magic, size, scale, data = ppm.split(b"\n", 3)
        width, height = map(int, size.split())
        assert magic == b"P6" and scale == b"255" and height == min(per, 104 - start) * rows
        red = data[::3]
        for row in range(0, height, rows):
            yield red[row * width:(row + rows) * width]


def column(image, x, y, width, height):
    # Four XZ slices per atlas row. Integrate up from the base of the record.
    stride = width * 4
    start = (y // 4) * height * stride + (y % 4) * width + x
    return image[start:start + height * stride:stride]


field = bytearray()
for density, air in zip(frames("d", 7, 2304), frames("a", 28, 576), strict=True):
    for j in range(16):
        for i in range(128):
            mass = sum(column(density, i * 2 + 1, j * 8 + 4, 256, 72)) / 72
            foam = sum(column(air, i, j * 4 + 2, 128, 36)) / 36
            field.extend((round(mass), round(min(255, 255 * foam / max(mass, 1)))))
assert len(field) == 104 * 16 * 128 * 2
Path("data").mkdir(exist_ok=True)
Path("data/columns.bin").write_bytes(field)
