"""Validate a training package and send its model to the Sipeed flash catalog."""

from io import BytesIO
import json
import re
import struct
from time import sleep
import unicodedata
from uuid import uuid4
from zipfile import BadZipFile, ZipFile
from zlib import crc32

from training import TrainingError, read_model_metadata

MAX_PACKAGE = 8 * 1024 * 1024
MAX_MODEL = 2 * 1024 * 1024
CHUNK_BYTES = 3072
REQUEST_GAP = 0.15


def validate_code(code):
    if not isinstance(code, str) or not re.fullmatch(r"[1-9][0-9]{5}", code):
        raise ValueError("Informe o código de seis dígitos exibido no LCD.")


def model_name(value):
    value = unicodedata.normalize("NFKD", value).encode("ascii", "ignore").decode().strip()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9 _-]{0,23}", value):
        raise ValueError("Use de 1 a 24 caracteres no nome: letras, números, espaços, hífen ou sublinhado.")
    return value


def unpack_package(contents, name):
    try:
        with ZipFile(BytesIO(contents)) as archive:
            limit_by_name = {"m.kmodel": MAX_MODEL, "boot.py": 32768, "labels.txt": 32768}
            for member, limit in limit_by_name.items():
                if sum(info.filename == member for info in archive.infolist()) != 1:
                    raise ValueError("O ZIP precisa conter um único arquivo " + member + ".")
                if archive.getinfo(member).file_size > limit:
                    raise ValueError("O conteúdo ultrapassa o limite da placa.")
            model, metadata = read_model_metadata(archive)
    except (BadZipFile, RuntimeError, NotImplementedError, TrainingError, UnicodeError, SyntaxError) as error:
        raise ValueError("Use um pacote ZIP de detecção gerado pela ferramenta.") from error
    labels = metadata["classes"]
    anchors = metadata["ancoras"]
    if (metadata["saida"]["grade"] != [7, 7] or len(labels) > 15
            or any(not re.fullmatch(r"[a-z0-9_]{1,32}", label) for label in labels)
            or any(anchor > 64 for anchor in anchors)):
        raise ValueError("O pacote deve usar o detector YOLOv2 de 224 × 224 gerado pela ferramenta.")
    scratch, = struct.unpack_from("<I", model, 20)
    layer_count, = struct.unpack_from("<I", model, 12)
    if not 0 < scratch <= 256 * 1024 or layer_count > 128:
        raise ValueError("O modelo excede o limite de memória de execução da placa.")
    layers = struct.iter_unpack("<II", model[36:36 + layer_count * 8])
    position = 36 + layer_count * 8
    for layer, size in layers:
        if layer not in (10240, 12) or not size or size > len(model) - position:
            raise ValueError("O modelo contém uma camada incompatível.")
        position += size
    if position != len(model):
        raise ValueError("O tamanho das camadas diverge do arquivo do modelo.")
    packed_labels = b"".join(struct.pack("33s", label.encode("ascii")) for label in labels)
    metadata = struct.pack("<IIIHBB10f25s495s", len(model), crc32(model), scratch,
                           7, len(labels), 0, *anchors, name.encode("ascii"), packed_labels)
    return model, metadata


class InstallPlan:
    def __init__(self, request, address, name, contents):
        self.id = uuid4().hex
        self.address = address
        self.name = model_name(name)
        self.model, self.metadata = unpack_package(contents, self.name)
        inventory = json.loads(request(address, "/models", "GET"))
        self.generation = inventory["generation"]
        self.models = inventory["models"]
        self.free_slots = inventory["capacity"] - len(self.models)
        self.max_bytes = inventory["max_bytes"]
        size = len(self.model)
        if size > self.max_bytes:
            raise ValueError("O modelo ultrapassa o limite de tamanho informado pelo Sipeed.")
        self.eligible = [
            item for item in self.models if item["size"] >= size
            and all(other["id"] == item["id"] or other["name"] != self.name for other in self.models)
        ] if not self.free_slots else []
        if self.free_slots and any(item["name"] == self.name for item in self.models):
            raise ValueError("Já existe um modelo com esse nome. Escolha outro.")

    def summary(self):
        return {"id": self.id, "name": self.name, "size": len(self.model),
                "models": self.models, "free_slots": self.free_slots,
                "max_bytes": self.max_bytes, "eligible": self.eligible, "generation": self.generation}

    def validate_selection(self, code, replace):
        validate_code(code)
        if type(replace) is not int:
            raise ValueError("Seleção de substituição inválida.")
        if self.free_slots and replace == -1:
            return
        if any(item["id"] == replace for item in self.eligible):
            return
        raise ValueError("Selecione um modelo com tamanho igual ou maior para substituir.")

    def send(self, request, code, replace, progress):
        request(self.address, f"/models/begin/{replace}/{self.generation}/{code}", "POST", self.metadata)
        # The ESP still closes the AT link after the HTTP response reaches the PC.
        sleep(REQUEST_GAP)
        for offset in range(0, len(self.model), CHUNK_BYTES):
            chunk = self.model[offset:offset + CHUNK_BYTES]
            request(self.address, f"/models/chunk/{offset}/{code}", "POST", chunk)
            progress(offset + len(chunk))
            sleep(REQUEST_GAP)
        request(self.address, f"/models/commit/{code}", "POST", b"")
