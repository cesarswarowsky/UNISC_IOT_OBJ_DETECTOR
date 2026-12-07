"""HTTP adapter for the Sipeed firmware."""

from http.client import HTTPException
import ipaddress
import json
from threading import Lock
from time import sleep
from urllib.error import HTTPError, URLError
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener

from dataset import BMP_LENGTH

LOCAL_NETWORKS = tuple(ipaddress.ip_network(net) for net in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"))
CHUNK_BYTES = 3072
REQUEST_GAP = 0.15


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


class SipeedHttp:
    def __init__(self):
        self._lock = Lock()
        self._opener = build_opener(ProxyHandler({}), NoRedirect())

    def session(self):
        """Serialize device access, including all requests in an installation."""
        return self._lock

    def _request(self, address, path, method, data=None):
        capture = path == "/captura"
        request = Request(f"http://{address}{path}", data=data, method=method)
        try:
            with self._opener.open(request, timeout=65 if capture else 6) as response:
                if capture and response.headers.get_content_type() != "image/bmp":
                    raise DeviceError("O endereço não retornou uma foto do detector.")
                return response.read(BMP_LENGTH + 1 if capture else 4096)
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
        except (URLError, OSError, HTTPException) as error:
            raise DeviceError("O Sipeed não respondeu. Confira o IP e se o PC está na mesma rede.") from error

    def start_preview(self, address):
        with self.session():
            self._request(address, "/preview/start", "POST")

    def ping_preview(self, address):
        with self.session():
            self._request(address, "/preview/ping", "POST")

    def capture(self, address):
        with self.session():
            return self._request(address, "/captura", "GET")

    def catalog(self, address):
        response = self._request(address, "/models", "GET")
        try:
            catalog = json.loads(response)
            if not isinstance(catalog, dict) or not isinstance(catalog.get("models"), list):
                raise ValueError
            if any(type(catalog.get(key)) is not int for key in ("generation", "capacity", "max_bytes")):
                raise ValueError
            if any(not isinstance(model, dict) or type(model.get("id")) is not int
                   or not isinstance(model.get("name"), str) or type(model.get("size")) is not int
                   for model in catalog["models"]):
                raise ValueError
        except (UnicodeError, ValueError) as error:
            raise DeviceError("O Sipeed retornou um catálogo de modelos inválido.") from error
        return catalog

    def install_model(self, address, replace, revision, code, metadata, model, progress):
        self._request(address, f"/models/begin/{replace}/{revision}/{code}", "POST", metadata)
        # The ESP still closes the AT link after the HTTP response reaches the PC.
        sleep(REQUEST_GAP)
        for offset in range(0, len(model), CHUNK_BYTES):
            chunk = model[offset:offset + CHUNK_BYTES]
            self._request(address, f"/models/chunk/{offset}/{code}", "POST", chunk)
            progress(offset + len(chunk))
            sleep(REQUEST_GAP)
        self._request(address, f"/models/commit/{code}", "POST", b"")

    def delete_model(self, address, identifier, revision, code):
        self._request(address, f"/models/delete/{identifier}/{revision}/{code}", "POST", b"")
