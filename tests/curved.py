"""Run after make WITH_PROJ=1: python3 tests/curved.py [binary [legacy_binary]]."""

import math
import os
import struct
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path


ROCKPORT = (44.1928, -69.0851, 40, 40, 1.7, 0, 1, 3, 1)
DEMS = Path(__file__).resolve().parents[1] / 'hgt_files'


def generate(binary, output, args, dems, *, curved=True, error=None):
    cmd = [binary, *map(str, args), dems, output]
    if curved:
        cmd += ['--curved']
    run = subprocess.run(cmd, capture_output=True, text=True)
    if error is not None:
        assert run.returncode != 0 and error in run.stderr, run
        assert not output.exists()
    else:
        assert run.returncode == 0, run.stderr


def check_mesh(output, width, height, base):
    data = output.read_bytes()
    count, = struct.unpack_from('<I', data, 80)
    assert count == 4*((width-1)*height + (width-1) + height)
    assert len(data) == 84 + 50*count
    directed = Counter()
    top, bottom = set(), set()
    for tri in struct.iter_unpack('<12fH', data[84:]):
        assert all(map(math.isfinite, tri[:12]))
        a, b, c = (tuple(tri[i:i+3]) for i in (3, 6, 9))
        assert any(tri[:3]), 'degenerate triangle'
        directed.update(((a, b), (b, c), (c, a)))
        if all(v[2] == 0 for v in (a, b, c)):
            assert tri[2] < 0
            bottom.update((a, b, c))
        elif all(v[2] > 0 for v in (a, b, c)):
            assert tri[2] > 0
            top.update((a, b, c))
    assert all(n == directed[b, a] == 1 for (a, b), n in directed.items())
    assert len(top) == len(bottom) == width*(height+1)
    assert {(x, y, 0) for x, y, _ in top} == bottom
    assert math.isclose(min(z for _, _, z in top), base, abs_tol=1e-6)
    return top


def tile_name(south, west):
    return f'{"S" if south < 0 else "N"}{abs(south):02}{"W" if west < 0 else "E"}{abs(west):03}.hgt'


def write_tile(path, height):
    path.write_bytes(struct.pack('>h', height) * 1201**2)


def check_country_patch(binary, tmp):
    # Rotated, near 1,000 km wide, and crosses multiple HGT tile boundaries.
    lat, lon, w, h, angle, step = 43.5, -108.2, 13, 6, 20, 1200
    tile = tmp / 'constant.hgt'
    write_tile(tile, 0)
    for south in range(37, 49):
        for west in range(-109, -93):
            (tmp / tile_name(south, west)).hardlink_to(tile)
    output = tmp / 'country.stl'
    args = (lat, lon, w, h, 1, angle, 0, 3, step)
    generate(binary, output, args, tmp)
    top = check_mesh(output, w, h, 3)
    cx, cy, cz = min(top, key=lambda p: math.hypot(*p[:2]))
    assert math.hypot(cx, cy) < 1e-6
    # On a near-spherical Earth each equal-height point falls roughly r²/(2R)
    # below the center's tangent plane. Allow for ellipsoid and geoid variation.
    for x, y, z in top:
        sag = (x*x + y*y)*(92.7*step)/(2*6_371_000)
        assert abs(cz - z - sag) < 0.003, (x, y, z, sag)
    span = 2*max(math.hypot(x, y) for x, y, _ in top)
    assert 4 < (cz - 3)*200/span < 7
    # Independent cct reference using the inverse EGM96 grid shift and the
    # WGS84 topocentric transform at this patch's center (coordinates in metres).
    reference = ((0, 0, -19.411738),
                 (346427.447025, 550173.314690, -33276.065308),
                 (-405411.266458, -529169.090964, -34984.338647))
    for east, north, up in reference:
        sx, sy, sz = (v/(92.7*step) for v in (east, north, up))
        x, y, z = min(top, key=lambda p: math.hypot(p[0]-sx, p[1]-sy))
        assert math.hypot(x-sx, y-sy) < 2e-6
        assert math.isclose(z-cz, sz-reference[0][2]/(92.7*step), abs_tol=2e-6)
    generate(binary, tmp / 'country-4x.stl', (*args[:4], 4, *args[5:]), tmp)
    assert output.read_bytes() == (tmp / 'country-4x.stl').read_bytes()


def check_height_conversion(binary, tmp):
    # An elevation whose low byte sets the sign bit, and an adjacent negative
    # elevation. The closest vertex to the ENU origin is the center of this grid.
    tile = tmp / 'N44W070.hgt'
    args = (44.1938, -69.0861, 5, 4, 1, 0, 0, 2, 1)
    raw = bytearray(struct.pack('>h', -100) * 1201**2)
    for row in range(967, 970):
        for col in range(1096, 1099):
            struct.pack_into('>h', raw, 2*(row*1201 + col), 200)
    tile.write_bytes(raw)
    output = tmp / 'signed.stl'
    generate(binary, output, args, tmp)
    top = check_mesh(output, 5, 4, 2)
    relief = max(z for _, _, z in top) - 2
    assert math.isclose(relief, 300/92.7, abs_tol=0.001)
    assert any(2 < z < 2 + relief for _, _, z in top)
    generate(binary, output, (*args[:4], 2, *args[5:]), tmp)
    top = check_mesh(output, 5, 4, 2)
    assert math.isclose(max(z for _, _, z in top) - 2, 2*relief, abs_tol=0.001)

    bad = tmp / 'bad.stl'
    write_tile(tile, -32768)
    generate(binary, bad, args, tmp, error='void data')
    tile.write_bytes(b'')
    generate(binary, bad, args, tmp, error='expected a 1201 x 1201 SRTM3 HGT tile')
    generate(binary, bad, args, tmp / 'missing', error='N44W070.hgt')


def main(binary, legacy):
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        rockport = tmp / 'curved.stl'
        generate(binary, rockport, ROCKPORT, DEMS)
        check_mesh(rockport, 40, 40, 3)
        check_country_patch(binary, tmp)
        check_height_conversion(binary, tmp)
        if legacy:
            # The existing flat reader uses a short fixed-size filename buffer.
            # Use its documented relative DEM path for the baseline comparison.
            output, reference = tmp / 'flat.stl', tmp / 'reference.stl'
            os.chdir(DEMS.parent)
            generate(legacy, reference, ROCKPORT, 'hgt_files', curved=False)
            generate(binary, output, ROCKPORT, 'hgt_files', curved=False)
            assert output.read_bytes() == reference.read_bytes()
    print('Curved geometry, closed mesh, and input handling passed.'
          + (' Flat output matches the legacy binary byte-for-byte.' if legacy else ''))


if __name__ == '__main__':
    binaries = [Path(p).resolve() for p in (sys.argv[1:] or ['./celevstl'])]
    main(binaries[0], binaries[1] if len(binaries) > 1 else None)
