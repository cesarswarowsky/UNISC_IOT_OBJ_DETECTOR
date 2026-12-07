"""Run and track the Sipeed trainer in an isolated Docker job."""

import ast
from collections import deque
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import re
import shutil
import struct
import subprocess
from threading import Event, Lock, Thread
from uuid import uuid4
from zipfile import ZipFile

from dataset import TRAIN_MAX, TRAIN_MIN, check_training_counts

TRAINER = Path(__file__).resolve().parent / "trainer"
IMAGE = "unisc-maix-trainer:2"
PROGRESS = re.compile(r"progress:\s*(\d+(?:\.\d+)?)%")
ACTIVE = {"queued", "running", "stopping"}
ARTIFACTS = {"model": "m.kmodel", "package": "modelo-k210.zip", "log": "treinamento.log"}


class TrainingError(Exception):
    pass


def read_model_metadata(archive):
    model = archive.read("m.kmodel")
    if len(model) < 36:
        raise TrainingError("O treinador não produziu um KModel válido.")
    version, _, arch, layers, _, memory, outputs, offset, output_bytes = struct.unpack_from("<9I", model)
    if (version != 3 or arch != 0 or layers == 0 or outputs != 1
            or 36 + 8 * layers > len(model) or not 0 < output_bytes <= memory - offset):
        raise TrainingError("A saída do treinador é incompatível com o K210.")
    def assignment(source, name):
        for statement in ast.walk(ast.parse(source)):
            if (isinstance(statement, ast.Assign) and len(statement.targets) == 1
                    and isinstance(statement.targets[0], ast.Name) and statement.targets[0].id == name
                    and isinstance(statement.value, (ast.List, ast.Tuple))):
                return ast.literal_eval(statement.value)
        return None

    labels = assignment(archive.read("labels.txt").decode("utf-8"), "labels")
    anchors = assignment(archive.read("boot.py").decode("utf-8"), "anchors")
    if (not isinstance(labels, (tuple, list)) or not labels
            or not all(isinstance(label, str) for label in labels)
            or not isinstance(anchors, (tuple, list)) or len(anchors) != 10
            or any(type(value) not in (int, float) or not math.isfinite(value) or value <= 0 for value in anchors)):
        raise TrainingError("O pacote não contém as classes e âncoras do detector.")
    cell_bytes = 5 * (5 + len(labels)) * 4
    cells, remainder = divmod(output_bytes, cell_bytes)
    grid = math.isqrt(cells)
    if remainder or grid == 0 or grid * grid != cells:
        raise TrainingError("O tamanho da saída do detector difere da grade YOLOv2 esperada.")
    return model, {
        "formato": "KModel v3", "arquitetura": "YOLOv2",
        "entrada": {"largura": 224, "altura": 224, "cores": "RGB"},
        "preprocessamento": {"origem": [320, 240], "redimensionar": [224, 168], "interpolacao": "vizinho_mais_proximo",
                             "margem_vertical": 28, "cor_da_margem": [114, 114, 114]},
        "saida": {"grade": [grid, grid], "bytes": output_bytes, "tipo": "float32"},
        "classes": labels, "ancoras": anchors
    }


class Training:
    def __init__(self, dataset):
        self.dataset = dataset
        self.root = dataset.path.parent / "treinamentos"
        self.lock = Lock()
        self.cancelled = Event()
        self.lines = deque(maxlen=80)
        self.job = None
        self.process = None
        self.container = None
        self.worker = None
        snapshots = list(self.root.glob("*/estado.json"))
        if snapshots:
            last = max(snapshots, key=lambda path: path.stat().st_mtime)
            self.job = json.loads(last.read_text(encoding="utf-8"))
            log = last.parent / ARTIFACTS["log"]
            if log.exists():
                with log.open(encoding="utf-8", errors="replace") as stream:
                    self.lines.extend(line.rstrip() for line in stream)
            if self.job["status"] in ACTIVE:
                self.job.update(status="failed", message="A ferramenta foi encerrada durante o treinamento.")
                self.persist()

    def path(self):
        return self.root / self.job["id"]

    def persist(self):
        directory = self.path()
        temporary = directory / "estado.tmp"
        temporary.write_text(json.dumps(self.job, ensure_ascii=False), encoding="utf-8")
        temporary.replace(directory / "estado.json")

    def update(self, **values):
        with self.lock:
            self.job.update(values)
            self.persist()

    def status(self):
        with self.lock:
            return {"job": dict(self.job, log=list(self.lines)) if self.job else None,
                    "minimum": TRAIN_MIN, "maximum": TRAIN_MAX}

    def start(self, epochs):
        if type(epochs) is not int or not 1 <= epochs <= 100:
            raise ValueError("Escolha entre 1 e 100 épocas.")
        counts = check_training_counts({row["id"]: row["count"] for row in self.dataset.summary()["classes"]})
        docker = shutil.which("docker")
        if docker is None:
            raise TrainingError("Instale e inicie o Docker Desktop para treinar localmente.")
        with self.lock:
            if self.job and self.job["status"] in ACTIVE:
                raise TrainingError("Já existe um treinamento em andamento.")
            self.job = {
                "id": uuid4().hex, "status": "queued", "message": "Preparando conjunto de treinamento.",
                "epochs": epochs, "progress": 0, "phase": "dataset", "counts": counts,
                "started_at": datetime.now(timezone.utc).isoformat(),
            }
            self.path().mkdir(parents=True)
            self.lines.clear()
            self.cancelled.clear()
            self.persist()
            self.worker = Thread(target=self.run, args=(docker, epochs), daemon=True)
            self.worker.start()
        return self.status()

    def cancel(self):
        with self.lock:
            if not self.job or self.job["status"] not in ACTIVE:
                return
            self.cancelled.set()
            self.job.update(status="stopping", message="Cancelando treinamento.")
            self.persist()
            process, container = self.process, self.container
        if process and process.poll() is None:
            if container:
                try:
                    subprocess.run([container[0], "stop", "--time", "2", container[1]], timeout=10,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
                except (subprocess.TimeoutExpired, OSError):
                    pass
            if process.poll() is None:
                process.terminate()

    def close(self):
        if self.worker and self.worker.is_alive():
            self.cancel()
            self.worker.join(timeout=12)

    def check_cancelled(self):
        if self.cancelled.is_set():
            raise TrainingError("Treinamento cancelado.")

    def artifact(self, job_id, kind):
        if not re.fullmatch(r"[a-f0-9]{32}", job_id) or kind not in ARTIFACTS:
            return None
        directory = self.root / job_id
        try:
            job = json.loads((directory / "estado.json").read_text(encoding="utf-8"))
        except FileNotFoundError:
            return None
        path = directory / ARTIFACTS[kind]
        if path.is_file() and (kind == "log" or job["status"] == "done"):
            return path
        return None

    def run_command(self, args, log, track_progress=False, container=None):
        with self.lock:
            self.check_cancelled()
            process = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                       encoding="utf-8", errors="replace")
            self.process = process
            self.container = container
        try:
            with process.stdout as stream:
                for line in stream:
                    message = "".join(character for character in line.strip() if character.isprintable())
                    if message:
                        log.write(message + "\n")
                        log.flush()
                        with self.lock:
                            self.lines.append(message[:800])
                    if track_progress and "now generate kmodel" in message:
                        self.update(phase="convert", message="Convertendo para KModel v3.")
                    elif track_progress and (match := PROGRESS.search(message)):
                        self.update(progress=min(99, int(float(match.group(1)))))
            result = process.wait()
        finally:
            with self.lock:
                self.process = None
                self.container = None
        self.check_cancelled()
        return result

    def run(self, docker, epochs):
        directory = self.path().resolve()
        try:
            with (directory / ARTIFACTS["log"]).open("w", encoding="utf-8") as log:
                self.check_cancelled()
                with self.dataset.export(for_training=True) as dataset_zip, (directory / "dataset.zip").open("wb") as output:
                    shutil.copyfileobj(dataset_zip, output)
                self.update(status="running", phase="prepare", message="Verificando o ambiente Docker.")
                if self.run_command([docker, "info", "--format", "{{.OSType}}"], log):
                    raise TrainingError("Inicie o Docker Desktop no modo de contêineres Linux.")
                if self.run_command([docker, "image", "inspect", "--format", "{{.Id}}", IMAGE], log):
                    self.update(message="Instalando dependências do treinador. A primeira execução pode demorar.")
                    if self.run_command([docker, "build", "--platform", "linux/amd64", "--progress", "plain",
                                         "-t", IMAGE, str(TRAINER)], log):
                        raise TrainingError("O ambiente de treinamento não pôde ser preparado. Consulte o log.")
                name = f"unisc-train-{directory.name[:12]}"
                self.update(phase="train", message="Treinando o detector YOLOv2.")
                result = self.run_command(
                    [docker, "run", "--rm", "--name", name, "--platform", "linux/amd64", "--network", "none",
                     "--mount", f"type=bind,source={directory},target=/work",
                     "-e", f"UNISC_EPOCHS={epochs}", "-e", f"UNISC_TRAIN_MIN={TRAIN_MIN}", IMAGE],
                    log, track_progress=True, container=(docker, name))
                archives = list((directory / "output").glob("maixhub_detector_result_*.zip"))
                if result or len(archives) != 1:
                    raise TrainingError("O treinamento terminou sem um modelo exportável. Consulte o log.")
                self.check_cancelled()
                with ZipFile(archives[0]) as archive:
                    model, metadata = read_model_metadata(archive)
                    with ZipFile(directory / ARTIFACTS["package"], "w") as package:
                        for entry in archive.infolist():
                            data = archive.read(entry)
                            if entry.filename == "boot.py":
                                # The upstream template contains a hardcoded example class list and window.
                                source = data.decode("utf-8")
                                source = re.sub(r"(?m)^(\s*labels\s*=\s*)\[[^\r\n]*\]",
                                                lambda match: match[1] + repr(metadata["classes"]), source)
                                source = source.replace("sensor_window=(240, 240)", "sensor_window=(224, 224)")
                                data = source.encode("utf-8")
                            package.writestr(entry, data)
                        package.writestr("modelo.json", json.dumps(metadata, ensure_ascii=False, indent=2) + "\n")
                (directory / ARTIFACTS["model"]).write_bytes(model)
            self.check_cancelled()
            self.update(status="done", phase="complete", progress=100, message="Modelo K210 pronto para baixar.")
        except Exception as error:
            destination = "cancelled" if self.cancelled.is_set() else "failed"
            detail = "Treinamento cancelado." if destination == "cancelled" else str(error)
            self.update(status=destination, message=detail or "Erro inesperado no treinamento.")
