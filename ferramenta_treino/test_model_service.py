import io
import struct
from threading import Lock
import unittest
from zipfile import ZipFile

from model_install import ModelService
from sipeed import DeviceError


def training_package():
    # Minimal binary for the package parser. This fixture never reaches a KPU.
    model = struct.pack("<11I", 3, 0, 0, 1, 0, 5880, 1, 0, 5880, 12, 4) + bytes(4)
    output = io.BytesIO()
    with ZipFile(output, "w") as archive:
        archive.writestr("m.kmodel", model)
        archive.writestr("boot.py", f"anchors = {[1, 1] * 5!r}")
        archive.writestr("labels.txt", "labels = ['teclado']")
    return output.getvalue()


class FakeSipeed:
    def __init__(self):
        self.lock = Lock()
        self.models = [{"id": 0, "name": "Existente", "size": 100}]
        self.calls = []

    def session(self):
        return self.lock

    def catalog(self, address):
        self.calls.append(("catalog", address, self.lock.locked()))
        return {"generation": 3, "capacity": 1, "max_bytes": 4096, "models": self.models.copy()}

    def install_model(self, address, replace, revision, code, metadata, model, progress):
        self.calls.append(("install", address, replace, revision, code, self.lock.locked()))
        progress(len(model))

    def delete_model(self, address, identifier, revision, code):
        self.calls.append(("delete", address, identifier, revision, code, self.lock.locked()))
        if revision != 3:
            raise DeviceError("Catálogo desatualizado.")
        self.models.clear()


class ModelServiceTests(unittest.TestCase):
    ip = "192.168.101.64"
    code = "123456"

    def setUp(self):
        self.device = FakeSipeed()
        self.service = ModelService(self.device)

    def prepare(self):
        return self.service.prepare(self.ip, "Teclado", training_package())

    def test_install_validates_selection_and_consumes_plan(self):
        plan = self.prepare()
        progress = []
        def start():
            progress.append("start")

        with self.assertRaises(ValueError):
            self.service.install(plan["id"], self.code, -1, start, progress.append)
        self.assertEqual(progress, [])
        self.assertEqual(self.service.install(plan["id"], self.code, 0, start, progress.append), "Teclado")
        self.assertEqual(progress, ["start", plan["size"]])
        self.assertEqual(self.device.calls[-1], ("install", self.ip, 0, 3, self.code, True))
        with self.assertRaises(ValueError):
            self.service.install(plan["id"], self.code, 0, start, progress.append)

    def test_failed_delete_preserves_plan(self):
        plan = self.prepare()
        with self.assertRaises(DeviceError):
            self.service.delete(self.ip, 0, 2, self.code)
        self.assertEqual(len(self.service.catalog(self.ip)["models"]), 1)
        self.assertEqual(self.service.install(plan["id"], self.code, 0, lambda: None, lambda _: None), "Teclado")

    def test_successful_delete_invalidates_plan(self):
        plan = self.prepare()
        self.service.delete(self.ip, 0, 3, self.code)
        self.assertEqual(self.device.calls[-1], ("delete", self.ip, 0, 3, self.code, True))
        self.assertEqual(self.service.catalog(self.ip)["models"], [])
        with self.assertRaises(ValueError):
            self.service.install(plan["id"], self.code, 0, self.fail, self.fail)
