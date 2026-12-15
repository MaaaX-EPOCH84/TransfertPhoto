#!/usr/bin/env python3
"""Fabrique les HEIF d'essai de heif_image_test.cpp.

Aucun encodeur HEIF n'est à portée sur la machine de développement : ffmpeg
(libx265) encode chaque image en HEVC dans un MP4, j'en reprends le hvcC et
l'unique échantillon, et j'écris moi-même les boîtes HEIF autour. Ça permet
aussi de poser exactement les propriétés à éprouver : vignette, irot, imir,
10 bits, bloc EXIF.

    python3 make_heif.py DOSSIER_DE_SORTIE

Les images sont faites de quatre quarts unis. Image principale : rouge en
haut à gauche, vert en haut à droite, bleu en bas à gauche, blanc en bas à
droite. Vignette : cyan, magenta, jaune, noir, dans le même ordre, pour
savoir laquelle des deux a été décodée.
"""

import struct
import subprocess
import sys
import tempfile
from pathlib import Path

MAIN_COLOURS = ("red", "lime", "blue", "white")
THUMB_COLOURS = ("cyan", "magenta", "yellow", "black")


def box(kind: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", 8 + len(payload)) + kind + payload


def full_box(kind: bytes, version: int, flags: int, payload: bytes) -> bytes:
    return box(kind, struct.pack(">I", (version << 24) | flags) + payload)


def boxes(data: bytes):
    """Les boîtes d'un niveau : (type, contenu)."""
    pos = 0
    while pos + 8 <= len(data):
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        yield kind, data[pos + 8:pos + size]
        pos += size


def find(data: bytes, path):
    """Le contenu de la boîte au bout du chemin, ou None."""
    for kind, payload in boxes(data):
        if kind == path[0]:
            if len(path) == 1:
                return payload
            if kind == b"stsd":
                payload = payload[8:]  # version, drapeaux, nombre d'entrées
            elif kind == b"hvc1":
                payload = payload[78:]  # en-tête d'une entrée visuelle
            found = find(payload, path[1:])
            if found is not None:
                return found
    return None


def encode_hevc(width: int, height: int, colours, ten_bits: bool):
    """Un hvcC et un échantillon HEVC d'une image en quatre quarts."""
    w, h = width // 2, height // 2
    sources = ";".join(f"color={c}:s={w}x{h}:d=1[q{i}]" for i, c in enumerate(colours))
    graph = f"{sources};[q0][q1]hstack[t];[q2][q3]hstack[b];[t][b]vstack[v]"
    with tempfile.TemporaryDirectory() as work:
        mp4 = Path(work) / "image.mp4"
        subprocess.run(
            ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-filter_complex", graph,
             "-map", "[v]", "-frames:v", "1", "-c:v", "libx265",
             "-x265-params", "log-level=error:keyint=1",
             "-pix_fmt", "yuv420p10le" if ten_bits else "yuv420p",
             "-tag:v", "hvc1", "-fflags", "+bitexact", str(mp4)],
            check=True)
        data = mp4.read_bytes()
    hvcc = find(data, [b"moov", b"trak", b"mdia", b"minf", b"stbl", b"stsd", b"hvc1", b"hvcC"])
    sample = find(data, [b"mdat"])
    assert hvcc is not None and sample, "hvcC ou échantillon introuvable"
    return hvcc, sample


def exif_payload(orientation: int) -> bytes:
    """Un bloc EXIF HEIF : décalage de l'en-tête TIFF, puis un IFD à une entrée."""
    tiff = b"MM\x00\x2a" + struct.pack(">I", 8)
    tiff += struct.pack(">H", 1) + struct.pack(">HHIHH", 0x0112, 3, 1, orientation, 0) + struct.pack(">I", 0)
    return struct.pack(">I", 0) + tiff


def heif(main, thumb=None, irot=None, imir=None, exif_orientation=None, brand=b"heic", ten_bits=False,
         grid=False) -> bytes:
    """Un fichier HEIF. main et thumb : (largeur, hauteur, couleurs).

    grid : l'image principale en grille de quatre tuiles unies, une par
    quart, comme les photos d'iPhone (des tuiles de 512 × 512 chez eux)."""
    items = []  # (identifiant, type, données, propriétés [(index, essentielle)])
    properties = []

    def prop(data: bytes) -> int:
        properties.append(data)
        return len(properties)  # les index commencent à 1

    def coded(spec):
        width, height, colours = spec
        hvcc, sample = encode_hevc(width, height, colours, ten_bits)
        assoc = [(prop(box(b"hvcC", hvcc)), True),
                 (prop(full_box(b"ispe", 0, 0, struct.pack(">II", width, height))), False)]
        if ten_bits:
            assoc.append((prop(full_box(b"pixi", 0, 0, bytes([3, 10, 10, 10]))), False))
        return sample, assoc

    # Les transformations, dans l'ordre où elles s'appliquent.
    transforms = []
    if irot is not None:
        transforms.append((prop(box(b"irot", bytes([irot]))), True))
    if imir is not None:
        transforms.append((prop(box(b"imir", bytes([imir]))), True))
    references = b""
    tiles = []
    if grid:
        width, height, colours = main
        # version, drapeaux (dimensions sur 16 bits), lignes - 1, colonnes - 1
        layout = struct.pack(">BBBBHH", 0, 0, 1, 1, width, height)
        size = (prop(full_box(b"ispe", 0, 0, struct.pack(">II", width, height))), False)
        items.append((1, b"grid", layout, [size] + transforms))
        for index, colour in enumerate(colours):
            tile_sample, tile_assoc = coded((width // 2, height // 2, (colour,) * 4))
            tiles.append(4 + index)
            items.append((4 + index, b"hvc1", tile_sample, tile_assoc))
        references += box(b"dimg", struct.pack(">HH", 1, len(tiles)) + b"".join(struct.pack(">H", t) for t in tiles))
    else:
        sample, assoc = coded(main)
        items.append((1, b"hvc1", sample, assoc + transforms))
    if thumb is not None:
        thumb_sample, thumb_assoc = coded(thumb)
        # Une vignette porte les mêmes transformations que son image.
        items.append((2, b"hvc1", thumb_sample, thumb_assoc + transforms))
        references += box(b"thmb", struct.pack(">HHH", 2, 1, 1))
    if exif_orientation is not None:
        items.append((3, b"Exif", exif_payload(exif_orientation), []))
        references += box(b"cdsc", struct.pack(">HHH", 3, 1, 1))

    def meta(offsets):
        hdlr = full_box(b"hdlr", 0, 0, struct.pack(">I4s12s", 0, b"pict", b"") + b"\x00")
        pitm = full_box(b"pitm", 0, 0, struct.pack(">H", 1))
        iloc_body = struct.pack(">BBH", 0x44, 0x00, len(items))
        for (item_id, _, data, _), offset in zip(items, offsets):
            iloc_body += struct.pack(">HHHII", item_id, 0, 1, offset, len(data))
        iloc = full_box(b"iloc", 0, 0, iloc_body)
        # Les tuiles d'une grille sont cachées (drapeau 1) : ce ne sont pas
        # des images à montrer.
        infes = b"".join(full_box(b"infe", 2, 1 if item_id in tiles else 0,
                                  struct.pack(">HH4s", item_id, 0, kind) + b"\x00")
                         for item_id, kind, _, _ in items)
        iinf = full_box(b"iinf", 0, 0, struct.pack(">H", len(items)) + infes)
        iref = full_box(b"iref", 0, 0, references) if references else b""
        ipma_body = struct.pack(">I", sum(1 for item in items if item[3]))
        for item_id, _, _, assoc in items:
            if assoc:
                ipma_body += struct.pack(">HB", item_id, len(assoc))
                ipma_body += bytes((0x80 if essential else 0) | index for index, essential in assoc)
        iprp = box(b"iprp", box(b"ipco", b"".join(properties)) + full_box(b"ipma", 0, 0, ipma_body))
        return full_box(b"meta", 0, 0, hdlr + pitm + iloc + iinf + iref + iprp)

    ftyp = box(b"ftyp", brand + struct.pack(">I", 0) + b"mif1" + brand)
    # Une première passe pour connaître la taille de meta, qui ne dépend pas
    # des décalages.
    head = len(ftyp) + len(meta([0] * len(items))) + 8
    offsets = []
    for _, _, data, _ in items:
        offsets.append(head)
        head += len(data)
    mdat = box(b"mdat", b"".join(data for _, _, data, _ in items))
    return ftyp + meta(offsets) + mdat


def main():
    out = Path(sys.argv[1])
    quarters = (256, 192, MAIN_COLOURS)
    samples = {
        "heif_plain.heic": heif(quarters),
        # Comme un iPhone : une grille de tuiles, une vignette, l'EXIF.
        "heif_grid.heic": heif(quarters, grid=True, thumb=(160, 120, THUMB_COLOURS), exif_orientation=1),
        "heif_thumbnail.heic": heif(quarters, thumb=(160, 120, THUMB_COLOURS)),
        "heif_small_thumbnail.heic": heif(quarters, thumb=(64, 48, THUMB_COLOURS)),
        # irot : quarts de tour dans le sens inverse des aiguilles d'une montre.
        "heif_irot1.heic": heif(quarters, irot=1, thumb=(160, 120, THUMB_COLOURS)),
        "heif_irot3.heic": heif(quarters, irot=3),
        "heif_imir0.heic": heif(quarters, imir=0),
        "heif_irot1_imir1.heic": heif(quarters, irot=1, imir=1),
        # Un quart de tour par irot, et l'EXIF qui le dit aussi, comme un
        # iPhone : il ne doit pas être appliqué deux fois.
        "heif_exif6.heic": heif(quarters, irot=3, exif_orientation=6),
        # Comme un boîtier Canon en HEIF 10 bits.
        "heif_10bit.hif": heif(quarters, brand=b"heix", ten_bits=True),
    }
    for name, data in samples.items():
        (out / name).write_bytes(data)
        print(f"{name} : {len(data)} octets")


if __name__ == "__main__":
    main()
