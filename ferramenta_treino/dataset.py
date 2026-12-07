"""Local storage and Pascal VOC export for the Sipeed collector."""

from contextlib import contextmanager
from pathlib import Path
import json
import re
import sqlite3
import struct
import tempfile
import unicodedata
from uuid import uuid4
import xml.etree.ElementTree as ET
import zipfile
import zlib

WIDTH, HEIGHT = 320, 240
SIZE = 224
EXPORT_HEIGHT = SIZE * HEIGHT // WIDTH
PAD_TOP = (SIZE - EXPORT_HEIGHT) // 2
BMP_OFFSET = 66
BMP_LENGTH = BMP_OFFSET + WIDTH * HEIGHT * 2
TRAIN_MIN = 10
TRAIN_MAX = 2000


def check_training_counts(counts):
    used = {label: count for label, count in counts.items() if count > 0}
    if not used:
        raise ValueError("Salve fotos anotadas antes de iniciar o treinamento.")
    limits = [f"{label} ({count})" for label, count in used.items() if not TRAIN_MIN <= count <= TRAIN_MAX]
    if limits:
        raise ValueError(f"O treinador aceita de {TRAIN_MIN} a {TRAIN_MAX} caixas por classe. "
                         f"Ajuste: {', '.join(limits)}.")
    return used


def validate_bmp(data):
    if (len(data) != BMP_LENGTH or data[:2] != b"BM"
            or struct.unpack_from("<I4xI", data, 2) != (BMP_LENGTH, BMP_OFFSET)
            or struct.unpack_from("<IiiHHI", data, 14) != (40, WIDTH, -HEIGHT, 1, 16, 3)
            or struct.unpack_from("<III", data, 54) != (0xF800, 0x07E0, 0x001F)):
        raise ValueError("O Sipeed retornou uma imagem fora do formato esperado.")


def training_png(bmp):
    """Resize the 4:3 image with padding. Annotations use the same transform."""
    rows = bytearray(b"\x00" + bytes([114]) * (SIZE * 3)) * PAD_TOP
    for y in range(EXPORT_HEIGHT):
        rows.append(0)
        offset = BMP_OFFSET + (y * HEIGHT // EXPORT_HEIGHT) * WIDTH * 2
        for x in range(SIZE):
            index = offset + (x * WIDTH // SIZE) * 2
            pixel = bmp[index] | (bmp[index + 1] << 8)
            red, green, blue = pixel >> 11, (pixel >> 5) & 63, pixel & 31
            rows.extend(((red << 3) | (red >> 2), (green << 2) | (green >> 4),
                         (blue << 3) | (blue >> 2)))
    rows.extend((b"\x00" + bytes([114]) * (SIZE * 3)) * PAD_TOP)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 3)) + chunk(b"IEND", b""))


def voc_xml(filename, boxes):
    root = ET.Element("annotation")
    ET.SubElement(root, "folder").text = "images"
    ET.SubElement(root, "filename").text = filename
    ET.SubElement(root, "path").text = f"images/{filename}"
    size = ET.SubElement(root, "size")
    for tag, value in (("width", SIZE), ("height", SIZE), ("depth", 3)):
        ET.SubElement(size, tag).text = str(value)
    ET.SubElement(root, "segmented").text = "0"
    for box in boxes:
        item = ET.SubElement(root, "object")
        ET.SubElement(item, "name").text = box["class_id"]
        ET.SubElement(item, "difficult").text = "0"
        bounds = ET.SubElement(item, "bndbox")
        for name, value in (
            ("xmin", box["xmin"] * SIZE // WIDTH),
            ("ymin", box["ymin"] * EXPORT_HEIGHT // HEIGHT + PAD_TOP),
            ("xmax", (box["xmax"] * SIZE + WIDTH - 1) // WIDTH),
            ("ymax", (box["ymax"] * EXPORT_HEIGHT + HEIGHT - 1) // HEIGHT + PAD_TOP),
        ):
            ET.SubElement(bounds, name).text = str(value)
    ET.indent(root)
    return ET.tostring(root, encoding="utf-8", xml_declaration=True)


def class_id(name):
    ascii_name = unicodedata.normalize("NFKD", name.casefold()).encode("ascii", "ignore").decode()
    return re.sub(r"[^a-z0-9]+", "_", ascii_name).strip("_")


class Dataset:
    def __init__(self, directory: Path):
        directory.mkdir(parents=True, exist_ok=True)
        self.path = directory / "capturas.sqlite3"
        with self.connect() as db:
            db.executescript("""
                PRAGMA journal_mode = WAL;
                CREATE TABLE IF NOT EXISTS classes (
                    id TEXT PRIMARY KEY,
                    name TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS photos (
                    id TEXT PRIMARY KEY,
                    captured_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
                    bmp BLOB NOT NULL,
                    boxes TEXT NOT NULL DEFAULT '[]',
                    revision INTEGER NOT NULL DEFAULT 0
                );
                INSERT OR IGNORE INTO classes VALUES ('teclado', 'Teclado'), ('celular', 'Celular');
            """)

    @contextmanager
    def connect(self):
        db = sqlite3.connect(self.path)
        db.row_factory = sqlite3.Row
        try:
            with db:
                yield db
        finally:
            db.close()

    def summary(self):
        with self.connect() as db:
            db.execute("BEGIN")
            classes = [dict(row, count=0, photos=0) for row in db.execute("SELECT * FROM classes ORDER BY rowid")]
            photos = []
            counts = {row["id"]: row for row in classes}
            for row in db.execute("SELECT id, captured_at, boxes, revision FROM photos ORDER BY captured_at DESC, rowid DESC"):
                boxes = json.loads(row["boxes"])
                photos.append(dict(row, boxes=boxes))
                for box in boxes:
                    counts[box["class_id"]]["count"] += 1
                for label in {box["class_id"] for box in boxes}:
                    counts[label]["photos"] += 1
        return {"classes": classes, "photos": photos, "width": WIDTH, "height": HEIGHT}

    def add_class(self, name):
        if not isinstance(name, str):
            raise ValueError("Informe um nome de classe.")
        name = name.strip()
        identifier = class_id(name)
        if not identifier or len(name) > 32 or any(ord(char) < 32 for char in name):
            raise ValueError("Use um nome curto com letras ou números.")
        with self.connect() as db:
            db.execute("BEGIN IMMEDIATE")
            if db.execute("SELECT COUNT(*) FROM classes").fetchone()[0] >= 15:
                raise ValueError("O conjunto pode ter até 15 classes.")
            try:
                db.execute("INSERT INTO classes VALUES (?, ?)", (identifier, name))
            except sqlite3.IntegrityError as error:
                raise ValueError("Já existe uma classe com esse nome ou identificador.") from error
        return {"id": identifier, "name": name}

    def add_photo(self, bmp):
        validate_bmp(bmp)
        identifier = uuid4().hex
        with self.connect() as db:
            db.execute("INSERT INTO photos (id, bmp) VALUES (?, ?)", (identifier, bmp))
        return identifier

    def image(self, identifier):
        with self.connect() as db:
            row = db.execute("SELECT bmp FROM photos WHERE id = ?", (identifier,)).fetchone()
        return None if row is None else row["bmp"]

    def save_boxes(self, identifier, boxes, revision):
        if not isinstance(boxes, list) or len(boxes) > 100 or type(revision) is not int:
            raise ValueError("Anotações inválidas ou acima do limite de 100 caixas.")
        clean = []
        with self.connect() as db:
            labels = {row["id"] for row in db.execute("SELECT id FROM classes")}
            for box in boxes:
                if not isinstance(box, dict) or not isinstance(box.get("class_id"), str) or box["class_id"] not in labels:
                    raise ValueError("Cada caixa precisa de uma classe cadastrada.")
                coordinates = [box.get(key) for key in ("xmin", "ymin", "xmax", "ymax")]
                if any(type(value) is not int for value in coordinates):
                    raise ValueError("As coordenadas das caixas devem ser números inteiros.")
                x1, y1, x2, y2 = coordinates
                if not (0 <= x1 < x2 <= WIDTH and 0 <= y1 < y2 <= HEIGHT):
                    raise ValueError("Há uma caixa vazia ou fora da foto.")
                clean.append({"class_id": box["class_id"], "xmin": x1, "ymin": y1, "xmax": x2, "ymax": y2})
            cursor = db.execute("UPDATE photos SET boxes = ?, revision = revision + 1 WHERE id = ? AND revision = ?",
                                (json.dumps(clean), identifier, revision))
            if cursor.rowcount == 0:
                return None
        return {"boxes": clean, "revision": revision + 1}

    def export(self, for_training=False):
        output = tempfile.SpooledTemporaryFile(max_size=4 * 1024 * 1024)
        prefix = "dataset/" if for_training else ""
        try:
            with self.connect() as db, zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
                db.execute("BEGIN")
                labels = [row["id"] for row in db.execute("SELECT id FROM classes ORDER BY rowid")]
                counts = {label: 0 for label in labels}
                if for_training:
                    for row in db.execute("SELECT boxes FROM photos WHERE boxes != '[]'"):
                        for box in json.loads(row["boxes"]):
                            counts[box["class_id"]] += 1
                    check_training_counts(counts)
                used = set()
                for photo in db.execute("SELECT id, bmp, boxes FROM photos WHERE boxes != '[]' ORDER BY rowid"):
                    boxes = json.loads(photo["boxes"])
                    used.update(box["class_id"] for box in boxes)
                    name = f"{photo['id']}.png"
                    archive.writestr(f"{prefix}images/{name}", training_png(photo["bmp"]))
                    archive.writestr(f"{prefix}xml/{photo['id']}.xml", voc_xml(name, boxes))
                if not used:
                    raise ValueError("Salve pelo menos uma foto anotada para exportar.")
                archive.writestr(f"{prefix}labels.txt", "\n".join(label for label in labels if label in used) + "\n")
            output.seek(0)
        except BaseException:
            output.close()
            raise
        return output
