"""Run the local UNISC dataset collector without external Python dependencies."""

import argparse
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import re
import shutil
from urllib.parse import parse_qs, urlsplit
import webbrowser

from dataset import Dataset
from model_install import MAX_PACKAGE, ModelService
from sipeed import DeviceError, SipeedHttp, private_ip
from training import Training, TrainingError

ROOT = Path(__file__).resolve().parent
STATIC = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/instalar-modelo": ("model-install.html", "text/html; charset=utf-8"),
    "/app.js": ("app.js", "text/javascript; charset=utf-8"),
    "/model-install.js": ("model-install.js", "text/javascript; charset=utf-8"),
    "/styles.css": ("styles.css", "text/css; charset=utf-8"),
}
PHOTO_PATH = re.compile(r"/api/photos/([a-f0-9]{32})(/image)?")
TRAINING_FILE = re.compile(r"/api/training/([a-f0-9]{32})/(model|package|log)")


class CollectorServer(ThreadingHTTPServer):
    def __init__(self, port, dataset, device=None):
        super().__init__(("127.0.0.1", port), Handler)
        self.dataset = dataset
        self.training = Training(dataset)
        self.device = SipeedHttp() if device is None else device
        self.models = ModelService(self.device)


class Handler(BaseHTTPRequestHandler):
    def send_headers(self, status, content_type, length, attachment=None):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(length))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        if attachment:
            self.send_header("Content-Disposition", f'attachment; filename="{attachment}"')
        self.end_headers()

    def send_bytes(self, data, content_type, status=HTTPStatus.OK):
        self.send_headers(status, content_type, len(data))
        self.wfile.write(data)

    def send_json(self, data, status=HTTPStatus.OK):
        self.send_bytes(json.dumps(data, ensure_ascii=False).encode("utf-8"), "application/json; charset=utf-8", status)

    def check_host(self, write=False):
        port = self.server.server_port
        hosts = {f"127.0.0.1:{port}", f"localhost:{port}"}
        host, origin = self.headers.get("Host"), self.headers.get("Origin")
        if host not in hosts or (write and origin is not None and origin != f"http://{host}"):
            self.send_json({"error": "Abra a ferramenta no endereço local."}, HTTPStatus.FORBIDDEN)
            return False
        return True

    def read_json(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if self.headers.get_content_type() != "application/json" or not 0 < length <= 32768:
                raise ValueError
            payload = json.loads(self.rfile.read(length))
            if not isinstance(payload, dict):
                raise ValueError
            return payload
        except (UnicodeError, ValueError) as error:
            raise ValueError("Pedido inválido.") from error

    def prepare_install(self, query):
        length = int(self.headers.get("Content-Length", "0"))
        if self.headers.get_content_type() != "application/zip" or not 0 < length <= MAX_PACKAGE:
            raise ValueError("Selecione um pacote ZIP de até 8 MiB.")
        fields = parse_qs(query)
        address = fields.get("ip", [""])[0]
        name = fields.get("name", [""])[0]
        contents = self.rfile.read(length)
        self.send_json(self.server.models.prepare(address, name, contents))

    def run_install(self, payload):
        def start_stream():
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "application/x-ndjson; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()

        def write_update(event):
            self.wfile.write((json.dumps(event, ensure_ascii=False) + "\n").encode("utf-8"))
            self.wfile.flush()

        try:
            name = self.server.models.install(payload.get("id"), payload.get("code"),
                                              payload.get("replace"), start_stream,
                                              lambda done: write_update({"sent": done}))
        except DeviceError as error:
            write_update({"error": str(error)})
        else:
            write_update({"done": True, "name": name})

    def do_GET(self):
        if not self.check_host():
            return
        dataset = self.server.dataset
        matched = PHOTO_PATH.fullmatch(self.path)
        artifact = TRAINING_FILE.fullmatch(self.path)
        try:
            if self.path in STATIC:
                filename, content_type = STATIC[self.path]
                self.send_bytes((ROOT / "static" / filename).read_bytes(), content_type)
            elif self.path == "/api/dataset":
                self.send_json(dataset.summary())
            elif self.path == "/api/training":
                self.send_json(self.server.training.status())
            elif artifact:
                path = self.server.training.artifact(*artifact.groups())
                if path is None:
                    self.send_json({"error": "O arquivo ainda não está disponível."}, HTTPStatus.NOT_FOUND)
                else:
                    kind = {"model": "application/octet-stream", "package": "application/zip",
                            "log": "text/plain; charset=utf-8"}[artifact.group(2)]
                    with path.open("rb") as data:
                        size = data.seek(0, 2)
                        data.seek(0)
                        self.send_headers(HTTPStatus.OK, kind, size, path.name)
                        # A live log may grow after Content-Length has been sent.
                        while size:
                            block = data.read(min(size, 65536))
                            if not block:
                                break
                            self.wfile.write(block)
                            size -= len(block)
            elif matched and matched.group(2):
                image = dataset.image(matched.group(1))
                if image is None:
                    self.send_json({"error": "Foto não encontrada."}, HTTPStatus.NOT_FOUND)
                else:
                    self.send_bytes(image, "image/bmp")
            elif self.path == "/api/export":
                with dataset.export() as archive:
                    archive.seek(0, 2)
                    self.send_headers(HTTPStatus.OK, "application/zip", archive.tell(), "unisc-dataset-voc.zip")
                    archive.seek(0)
                    shutil.copyfileobj(archive, self.wfile)
            else:
                self.send_json({"error": "Página não encontrada."}, HTTPStatus.NOT_FOUND)
        except ValueError as error:
            self.send_json({"error": str(error)}, HTTPStatus.BAD_REQUEST)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def do_POST(self):
        if not self.check_host(write=True):
            return
        dataset = self.server.dataset
        try:
            url = urlsplit(self.path)
            if url.path == "/api/models/prepare":
                self.prepare_install(url.query)
                return
            payload = self.read_json()
            matched = PHOTO_PATH.fullmatch(self.path)
            if self.path == "/api/device/start":
                self.server.device.start_preview(private_ip(payload.get("ip")))
                self.send_json({"ok": True})
            elif self.path == "/api/device/ping":
                self.server.device.ping_preview(private_ip(payload.get("ip")))
                self.send_json({"ok": True})
            elif self.path == "/api/device/capture":
                response = self.server.device.capture(private_ip(payload.get("ip")))
                self.send_json({"id": dataset.add_photo(response)}, HTTPStatus.CREATED)
            elif self.path == "/api/models/install":
                self.run_install(payload)
            elif self.path == "/api/models/catalog":
                self.send_json(self.server.models.catalog(payload.get("ip")))
            elif self.path == "/api/models/delete":
                self.server.models.delete(payload.get("ip"), payload.get("id"),
                                          payload.get("generation"), payload.get("code"))
                self.send_json({"ok": True})
            elif self.path == "/api/classes":
                self.send_json(dataset.add_class(payload.get("name")), HTTPStatus.CREATED)
            elif self.path == "/api/training/start":
                self.send_json(self.server.training.start(payload.get("epochs")), HTTPStatus.ACCEPTED)
            elif self.path == "/api/training/cancel":
                self.server.training.cancel()
                self.send_json(self.server.training.status())
            elif matched and not matched.group(2):
                result = dataset.save_boxes(matched.group(1), payload.get("boxes"), payload.get("revision"))
                if result is None:
                    self.send_json({"error": "A foto mudou em outra aba. Recarregue antes de editar."},
                                   HTTPStatus.CONFLICT)
                else:
                    self.send_json(result)
            else:
                self.send_json({"error": "Operação desconhecida."}, HTTPStatus.NOT_FOUND)
        except ValueError as error:
            self.send_json({"error": str(error)}, HTTPStatus.BAD_REQUEST)
        except DeviceError as error:
            self.send_json({"error": str(error)}, HTTPStatus.BAD_GATEWAY)
        except TrainingError as error:
            self.send_json({"error": str(error)}, HTTPStatus.CONFLICT)
        except (BrokenPipeError, ConnectionResetError):
            pass


def main():
    parser = argparse.ArgumentParser(description="Ferramenta local de coleta e anotação UNISC")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--data-dir", type=Path, default=ROOT / ".data")
    parser.add_argument("--open", action="store_true", help="abre a ferramenta no navegador")
    args = parser.parse_args()
    with CollectorServer(args.port, Dataset(args.data_dir)) as server:
        url = f"http://127.0.0.1:{server.server_port}/"
        print(f"Ferramenta UNISC em {url}", flush=True)
        if args.open:
            webbrowser.open(url)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            server.training.close()


if __name__ == "__main__":
    main()
