"""Run the local UNISC dataset collector without external Python dependencies."""

import argparse
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import ipaddress
import json
from pathlib import Path
import re
import shutil
from threading import Lock
from urllib.error import HTTPError, URLError
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener
from urllib.parse import parse_qs, urlsplit
import webbrowser

from dataset import BMP_LENGTH, Dataset
from model_install import MAX_PACKAGE, InstallPlan, validate_code
from training import Training, TrainingError

ROOT = Path(__file__).resolve().parent
STATIC = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/instalar-modelo": ("model-install.html", "text/html; charset=utf-8"),
    "/app.js": ("app.js", "text/javascript; charset=utf-8"),
    "/model-install.js": ("model-install.js", "text/javascript; charset=utf-8"),
    "/styles.css": ("styles.css", "text/css; charset=utf-8"),
}
DEVICE_PATHS = {
    "/api/device/start": ("/preview/start", "POST"),
    "/api/device/ping": ("/preview/ping", "POST"),
    "/api/device/capture": ("/captura", "GET"),
}
PHOTO_PATH = re.compile(r"/api/photos/([a-f0-9]{32})(/image)?")
TRAINING_FILE = re.compile(r"/api/training/([a-f0-9]{32})/(model|package|log)")
LOCAL_NETWORKS = tuple(ipaddress.ip_network(net) for net in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"))


class DeviceError(Exception):
    pass


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def private_ip(value):
    try:
        address = ipaddress.IPv4Address(value.strip())
    except (AttributeError, ValueError) as error:
        raise ValueError("Digite somente o endereço IPv4 do Sipeed mostrado no LCD.") from error
    if not any(address in network for network in LOCAL_NETWORKS):
        raise ValueError("Use um endereço IPv4 da rede local.")
    return str(address)


def device_request(address, path, method, data=None):
    opener = build_opener(ProxyHandler({}), NoRedirect())
    timeout = 65 if path == "/captura" else 6
    request = Request(f"http://{address}{path}", data=data, method=method)
    try:
        with opener.open(request, timeout=timeout) as response:
            if path == "/captura" and response.headers.get_content_type() != "image/bmp":
                raise DeviceError("O endereço não retornou uma foto do detector.")
            return response.read(BMP_LENGTH + 1 if path == "/captura" else 4096)
    except HTTPError as error:
        error.close()
        if error.code == 409 and path == "/preview/ping":
            raise DeviceError("A prévia terminou. Clique em Voltar ao vivo.") from error
        if error.code == 409 and path.startswith("/models/"):
            raise DeviceError("O Sipeed recusou a operação. Abra Gerenciar via Wi-Fi no LCD, confira o código e atualize a lista.") from error
        if error.code == 503 and path.startswith("/models"):
            raise DeviceError("A memória de modelos está indisponível no Sipeed.") from error
        if error.code == 503:
            raise DeviceError("O Sipeed está ocupado ou a câmera está indisponível.") from error
        raise DeviceError(f"O Sipeed respondeu com HTTP {error.code}. Confira o IP e o firmware.") from error
    except (URLError, OSError) as error:
        raise DeviceError("O Sipeed não respondeu. Confira o IP e se o PC está na mesma rede.") from error


class CollectorServer(ThreadingHTTPServer):
    def __init__(self, port, dataset):
        super().__init__(("127.0.0.1", port), Handler)
        self.dataset = dataset
        self.training = Training(dataset)
        self.device_lock = Lock()
        self.install_plan = None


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
        address = private_ip(fields.get("ip", [""])[0])
        name = fields.get("name", [""])[0]
        contents = self.rfile.read(length)
        with self.server.device_lock:
            plan = InstallPlan(device_request, address, name, contents)
            self.server.install_plan = plan
        self.send_json(plan.summary())

    def run_install(self, payload):
        with self.server.device_lock:
            plan = self.server.install_plan
            if plan is None or plan.id != payload.get("id"):
                raise ValueError("Consulte o espaço novamente.")
            code, replace = payload.get("code"), payload.get("replace")
            plan.validate_selection(code, replace)
            self.server.install_plan = None
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "application/x-ndjson; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()

            def write_update(event):
                self.wfile.write((json.dumps(event, ensure_ascii=False) + "\n").encode("utf-8"))
                self.wfile.flush()

            try:
                plan.send(device_request, code, replace, lambda done: write_update({"sent": done}))
            except DeviceError as error:
                write_update({"error": str(error)})
            else:
                write_update({"done": True, "name": plan.name})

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
            if self.path in DEVICE_PATHS:
                address = private_ip(payload.get("ip"))
                route, method = DEVICE_PATHS[self.path]
                with self.server.device_lock:
                    response = device_request(address, route, method)
                if route == "/captura":
                    self.send_json({"id": dataset.add_photo(response)}, HTTPStatus.CREATED)
                else:
                    self.send_json({"ok": True})
            elif self.path == "/api/models/install":
                self.run_install(payload)
            elif self.path == "/api/models/catalog":
                address = private_ip(payload.get("ip"))
                with self.server.device_lock:
                    catalog = json.loads(device_request(address, "/models", "GET"))
                self.send_json(catalog)
            elif self.path == "/api/models/delete":
                address = private_ip(payload.get("ip"))
                identifier, revision, code = payload.get("id"), payload.get("generation"), payload.get("code")
                validate_code(code)
                if (type(identifier) is not int or not 0 <= identifier < 4 or
                        type(revision) is not int or not 0 <= revision <= 0xffffffff):
                    raise ValueError("Atualize a lista e selecione um modelo instalado.")
                with self.server.device_lock:
                    device_request(address, f"/models/delete/{identifier}/{revision}/{code}", "POST", b"")
                    self.server.install_plan = None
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
