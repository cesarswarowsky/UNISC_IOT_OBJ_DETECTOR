const el = id => document.getElementById(id);
const canvas = el('canvas');
const context = canvas.getContext('2d');
const colors = ['#24c7ff', '#ffd44c', '#66e6a3', '#fc8291', '#c5a8ff', '#ffae5e'];
const drafts = new Map();
let dataset = { classes: [], photos: [], width: 320, height: 240 };
let selected = null;
let image = null;
let drag = null;
let deviceIp = '';
let mode = 'idle';
let busy = false;
let saving = false;
let ping = null;
let training = null;
let trainingAction = false;

function message(id, text, error = false) {
  el(id).textContent = text;
  el(id).classList.toggle('error', error);
}

async function request(path, body) {
  const options = body === undefined ? {} : {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body),
  };
  const response = await fetch(path, options);
  if (!response.ok) {
    const result = await response.json().catch(() => ({}));
    throw new Error(result.error || 'A operação não foi concluída.');
  }
  return response;
}

function photo() {
  return dataset.photos.find(item => item.id === selected);
}

function boxes() {
  return drafts.get(selected) || photo()?.boxes || [];
}

function quantity(count, singular, plural) {
  return `${count} ${count === 1 ? singular : plural}`;
}

function swatch(identifier) {
  const position = dataset.classes.findIndex(item => item.id === identifier);
  return colors[Math.max(0, position) % colors.length];
}

function classOptions(select, value) {
  select.replaceChildren(...dataset.classes.map(item => new Option(item.name, item.id)));
  if (dataset.classes.some(item => item.id === value)) select.value = value;
}

function controls() {
  el('connect').disabled = busy;
  el('device-ip').disabled = busy;
  el('capture').disabled = busy || mode === 'idle';
  el('capture').textContent = mode === 'frozen' ? 'Voltar ao vivo' : 'Capturar foto';
  el('save').disabled = saving || !drafts.has(selected);
  el('export').disabled = !dataset.photos.some(item => item.boxes.length);
  renderTraining();
}

function renderTraining() {
  if (!training) return;
  const job = training.job;
  const used = dataset.classes.filter(item => item.count > 0);
  const blockers = used.filter(item => item.count < training.minimum || item.count > training.maximum);
  const active = job && ['queued', 'running', 'stopping'].includes(job.status);
  const pending = drafts.size > 0;
  const message = !used.length ? 'Salve fotos anotadas para iniciar.' :
    blockers.length ? `Use de ${training.minimum} a ${training.maximum} caixas por classe. Ajuste ${blockers.map(item => `${item.name} (${item.count})`).join(', ')}.` :
    pending ? 'Salve as anotações pendentes antes de treinar.' : 'Conjunto pronto para treinamento no computador.';
  el('training-readiness').textContent = message;
  el('train-start').disabled = !used.length || blockers.length > 0 || pending || active || trainingAction;
  el('epochs').disabled = active || trainingAction;
  el('training-state').hidden = !job;
  if (!job) return;
  el('training-status').textContent = job.message;
  el('training-status').classList.toggle('error', job.status === 'failed');
  el('training-progress').value = job.progress;
  el('training-percent').textContent = `${job.progress}%`;
  el('train-cancel').hidden = !active;
  el('train-cancel').disabled = trainingAction || job.status === 'stopping';
  el('training-files').hidden = !job.log.length && job.status !== 'done';
  const root = `/api/training/${job.id}`;
  for (const type of ['package', 'model', 'log']) {
    const link = el(`download-${type}`);
    link.href = `${root}/${type}`;
    link.hidden = type !== 'log' && job.status !== 'done';
  }
  const log = job.log.join('\n');
  if (el('training-log').textContent !== log) {
    el('training-log').textContent = log;
    el('training-log').scrollTop = el('training-log').scrollHeight;
  }
}

async function trainingStatus() {
  if (trainingAction) return;
  training = await (await request('/api/training')).json();
  renderTraining();
}

async function trainingRequest(route, payload) {
  trainingAction = true;
  el('training-feedback').hidden = true;
  renderTraining();
  try {
    training = await (await request(route, payload)).json();
  } catch (error) {
    message('training-feedback', error.message, true);
    el('training-feedback').hidden = false;
  } finally {
    trainingAction = false;
    renderTraining();
  }
}

el('train-form').onsubmit = event => {
  event.preventDefault();
  trainingRequest('/api/training/start', { epochs: Number(el('epochs').value) });
};
el('train-cancel').onclick = () => trainingRequest('/api/training/cancel', {});
trainingStatus().catch(error => message('training-readiness', error.message, true));
setInterval(() => trainingStatus().catch(() => {}), 3000);

function draw() {
  if (!image) return;
  context.drawImage(image, 0, 0, canvas.width, canvas.height);
  const items = [...boxes(), ...(drag ? [drag.box] : [])];
  for (const [index, box] of items.entries()) {
    const color = swatch(box.class_id);
    context.strokeStyle = color;
    context.lineWidth = 1.5;
    context.strokeRect(box.xmin, box.ymin, box.xmax - box.xmin, box.ymax - box.ymin);
    const label = `${index + 1} ${dataset.classes.find(item => item.id === box.class_id)?.name || ''}`;
    context.font = '11px sans-serif';
    const width = context.measureText(label).width + 6;
    const x = Math.min(box.xmin, canvas.width - width);
    const y = box.ymin >= 15 ? box.ymin - 14 : box.ymin + 1;
    context.fillStyle = color;
    context.fillRect(x, y, width, 14);
    context.fillStyle = '#101f2d';
    context.fillText(label, x + 3, y + 11);
  }
}

function render() {
  const current = photo();
  const annotated = dataset.photos.filter(item => item.boxes.length).length;
  el('photo-count').textContent = `${quantity(dataset.photos.length, 'foto', 'fotos')} · ${quantity(annotated, 'anotada', 'anotadas')}`;
  el('photos').replaceChildren();
  for (const [index, item] of dataset.photos.entries()) {
    const button = document.createElement('button');
    button.type = 'button';
    button.ariaCurrent = item.id === selected ? 'true' : 'false';
    button.append(`Foto ${dataset.photos.length - index}`);
    const caption = document.createElement('small');
    caption.textContent = drafts.has(item.id) ? 'Alterações pendentes' :
      item.boxes.length ? quantity(item.boxes.length, 'caixa', 'caixas') : 'Aguardando anotação';
    button.append(caption);
    button.onclick = () => selectPhoto(item.id);
    el('photos').append(button);
  }
  el('photo-detail').textContent = current ?
    `320 × 240 · ${new Date(current.captured_at).toLocaleString('pt-BR')}` : '320 × 240 pixels';
  classOptions(el('box-class'), el('box-class').value);
  el('class-counts').replaceChildren();
  for (const item of dataset.classes) {
    const li = document.createElement('li');
    const label = document.createElement('span');
    const color = document.createElement('span');
    color.className = 'swatch';
    color.style.background = swatch(item.id);
    label.append(color, item.name);
    const count = document.createElement('span');
    count.textContent = `${quantity(item.photos, 'foto', 'fotos')} · ${quantity(item.count, 'caixa', 'caixas')}`;
    li.append(label, count);
    el('class-counts').append(li);
  }
  el('boxes').replaceChildren();
  if (!boxes().length) {
    const empty = document.createElement('li');
    empty.textContent = 'Nenhuma caixa';
    empty.className = 'muted';
    el('boxes').append(empty);
  }
  for (const [index, box] of boxes().entries()) {
    const row = document.createElement('li');
    const number = document.createElement('span');
    number.textContent = String(index + 1);
    const select = document.createElement('select');
    select.setAttribute('aria-label', `Classe da caixa ${index + 1}`);
    classOptions(select, box.class_id);
    select.onchange = () => editBoxes(boxes().map((item, i) =>
      i === index ? { ...item, class_id: select.value } : item));
    const remove = document.createElement('button');
    remove.type = 'button';
    remove.textContent = '×';
    remove.setAttribute('aria-label', `Remover caixa ${index + 1}`);
    remove.onclick = () => editBoxes(boxes().filter((_, i) => i !== index));
    row.append(number, select, remove);
    el('boxes').append(row);
  }
  controls();
  draw();
}

function selectPhoto(identifier) {
  selected = identifier;
  image = null;
  drag = null;
  canvas.hidden = true;
  el('placeholder').hidden = false;
  message('work-status', drafts.has(identifier) ? 'Há anotações ainda não salvas.' : '');
  if (!identifier) {
    el('placeholder').textContent = 'Ative a prévia no kit e capture uma foto.';
    render();
    return;
  }
  el('placeholder').textContent = 'Abrindo foto…';
  const next = new Image();
  next.onload = () => {
    if (selected !== identifier) return;
    image = next;
    canvas.hidden = false;
    el('placeholder').hidden = true;
    draw();
  };
  next.onerror = () => {
    if (selected === identifier) el('placeholder').textContent = 'Não foi possível abrir a foto.';
  };
  next.src = `/api/photos/${identifier}/image`;
  render();
}

async function refresh() {
  dataset = await (await request('/api/dataset')).json();
  render();
}

function editBoxes(next) {
  drafts.set(selected, next);
  message('work-status', 'Há anotações ainda não salvas.');
  render();
}

function position(event) {
  const rect = canvas.getBoundingClientRect();
  return {
    x: Math.max(0, Math.min(canvas.width, Math.round((event.clientX - rect.left) * canvas.width / rect.width))),
    y: Math.max(0, Math.min(canvas.height, Math.round((event.clientY - rect.top) * canvas.height / rect.height))),
  };
}

canvas.onpointerdown = event => {
  if (!image || !el('box-class').value || !event.isPrimary || event.button !== 0) return;
  if (boxes().length >= 100) {
    message('work-status', 'Limite de 100 caixas por foto.', true);
    return;
  }
  const origin = position(event);
  drag = { id: event.pointerId, origin, box: {
    class_id: el('box-class').value, xmin: origin.x, ymin: origin.y, xmax: origin.x, ymax: origin.y,
  } };
  canvas.setPointerCapture(event.pointerId);
};

canvas.onpointermove = event => {
  if (drag?.id !== event.pointerId) return;
  const point = position(event);
  Object.assign(drag.box, {
    xmin: Math.min(drag.origin.x, point.x), ymin: Math.min(drag.origin.y, point.y),
    xmax: Math.max(drag.origin.x, point.x), ymax: Math.max(drag.origin.y, point.y),
  });
  draw();
};

canvas.onpointerup = event => {
  if (drag?.id !== event.pointerId) return;
  canvas.onpointermove(event);
  const { box } = drag;
  drag = null;
  if (box.xmax - box.xmin >= 2 && box.ymax - box.ymin >= 2) editBoxes([...boxes(), box]);
  else draw();
};
canvas.onpointercancel = () => { drag = null; draw(); };

async function deviceJob(action) {
  if (busy) return;
  busy = true;
  controls();
  try {
    if (ping) await ping;
    await action();
  } catch (error) {
    mode = 'idle';
    message('device-status', error.message, true);
  } finally {
    busy = false;
    controls();
  }
}

async function startPreview() {
  message('device-status', 'Ativando a prévia no LCD…');
  await request('/api/device/start', { ip: deviceIp });
  mode = 'live';
  localStorage.setItem('unisc-device-ip', deviceIp);
  message('device-status', 'Câmera ao vivo no LCD. Enquadre o objeto e capture.');
}

el('device-ip').value = localStorage.getItem('unisc-device-ip') || '192.168.101.64';
el('device-ip').oninput = () => {
  mode = 'idle';
  message('device-status', 'Confirme o endereço para ativar a prévia.');
  controls();
};

el('connect-form').onsubmit = event => {
  event.preventDefault();
  deviceJob(async () => {
    deviceIp = el('device-ip').value.trim();
    await startPreview();
  });
};

el('capture').onclick = () => deviceJob(async () => {
  if (mode === 'frozen') {
    await startPreview();
    return;
  }
  if (mode !== 'live') return;
  message('device-status', 'Recebendo a foto congelada no LCD…');
  const result = await (await request('/api/device/capture', { ip: deviceIp })).json();
  mode = 'frozen';
  await refresh();
  selectPhoto(result.id);
  message('device-status', 'Foto recebida. Marque os objetos ou volte ao vivo para capturar outra.');
});

setInterval(() => {
  if (busy || ping || mode === 'idle') return;
  ping = request('/api/device/ping', { ip: deviceIp }).catch(error => {
    mode = 'idle';
    message('device-status', error.message, true);
    controls();
  }).finally(() => { ping = null; });
}, 4000);

el('save').onclick = async () => {
  const current = photo();
  const pending = drafts.get(selected);
  if (!current || !pending || saving) return;
  saving = true;
  controls();
  try {
    const result = await (await request(`/api/photos/${current.id}`,
      { boxes: pending, revision: current.revision })).json();
    Object.assign(current, result);
    if (drafts.get(current.id) === pending) drafts.delete(current.id);
    if (selected === current.id) {
      message('work-status', drafts.has(current.id) ? 'Há alterações posteriores ao último salvamento.' : 'Anotações salvas.');
    }
    await refresh();
  } catch (error) {
    message('work-status', error.message, true);
  } finally {
    saving = false;
    controls();
  }
};

el('add-class').onsubmit = async event => {
  event.preventDefault();
  const input = el('class-name');
  const button = event.submitter;
  button.disabled = true;
  try {
    const result = await (await request('/api/classes', { name: input.value })).json();
    input.value = '';
    await refresh();
    el('box-class').value = result.id;
    message('work-status', `Classe ${result.name} adicionada.`);
  } catch (error) {
    message('work-status', error.message, true);
  } finally {
    button.disabled = false;
  }
};

el('export').onclick = () => {
  if (drafts.size) {
    message('work-status', 'Salve as alterações pendentes antes de exportar.', true);
    return;
  }
  const link = document.createElement('a');
  link.href = '/api/export';
  link.download = 'unisc-dataset-voc.zip';
  link.click();
};

window.addEventListener('beforeunload', event => {
  if (drafts.size) event.preventDefault();
});

refresh().then(() => selectPhoto(dataset.photos[0]?.id || null))
  .catch(error => message('work-status', error.message, true));
