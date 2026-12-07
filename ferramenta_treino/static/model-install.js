const el = id => document.getElementById(id);
const formatSize = new Intl.NumberFormat('pt-BR', { maximumFractionDigits: 2 });
const size = bytes => formatSize.format(bytes / 1048576) + ' MiB';
let plan = null;
let busy = false;

el('ip').value = localStorage.getItem('unisc-device-ip') || '192.168.101.64';

function status(message, error = false) {
  el('status').textContent = message;
  el('status').classList.toggle('error', error);
}

function setBusy(value) {
  busy = value;
  document.querySelectorAll('.install-form input, .install-form select, .install-form button')
    .forEach(control => { control.disabled = value; });
}

function renderInventory() {
  el('inventory').hidden = false;
  el('models').replaceChildren(...plan.models.map(model => {
    const item = document.createElement('li');
    item.textContent = model.name + ' · ' + size(model.size);
    return item;
  }));
  el('space').textContent = [
    plan.free_slots + ' espaço(s) livre(s) de ' + (plan.free_slots + plan.models.length) + '.',
    'Limite por modelo de ' + size(plan.max_bytes) + '.',
    'Modelo selecionado: ' + size(plan.size) + '.',
  ].join(' ');
  el('replacement').hidden = plan.free_slots > 0;
  el('replace').replaceChildren(new Option('Escolha um modelo', ''), ...plan.eligible.map(
    item => new Option(item.name + ' · ' + size(item.size), item.id)));
  el('replace').required = !plan.free_slots;
  el('install').hidden = !plan.free_slots && !plan.eligible.length;
  el('submit').textContent = plan.free_slots ? 'Instalar no Sipeed' : 'Confirmar substituição';
  status(plan.free_slots ? 'Há espaço para instalar este modelo.' :
    plan.eligible.length ? 'A memória está ocupada. Escolha um modelo elegível para substituir ou volte.' :
      'A memória está ocupada e nenhum modelo instalado tem tamanho suficiente para a substituição.');
}

el('prepare').addEventListener('input', () => {
  plan = null;
  el('inventory').hidden = true;
  el('progress').hidden = true;
});

el('prepare').onsubmit = async event => {
  event.preventDefault();
  if (busy) return;
  const file = el('package').files[0];
  const query = new URLSearchParams({ ip: el('ip').value, name: el('name').value });
  setBusy(true);
  plan = null;
  el('inventory').hidden = true;
  el('progress').hidden = true;
  status('Verificando o pacote e consultando a placa…');
  try {
    const response = await fetch('/api/models/prepare?' + query, {
      method: 'POST', headers: { 'Content-Type': 'application/zip' }, body: file,
    });
    const result = await response.json();
    if (!response.ok) throw new Error(result.error);
    plan = result;
    localStorage.setItem('unisc-device-ip', el('ip').value.trim());
    renderInventory();
  } catch (error) {
    status(error.message, true);
  } finally {
    setBusy(false);
  }
};

async function installUpdates(response) {
  const reader = response.body.pipeThrough(new TextDecoderStream()).getReader();
  let pending = '';
  let complete = false;
  try {
    while (true) {
      const { value, done } = await reader.read();
      if (done) break;
      pending += value;
      const lines = pending.split('\n');
      pending = lines.pop();
      for (const line of lines) {
        const update = JSON.parse(line);
        if (update.error) throw new Error(update.error);
        if (update.done) complete = true;
        if (update.sent) {
          const percent = Math.min(99, Math.floor(update.sent / plan.size * 100));
          el('sent').value = percent;
          el('percent').textContent = percent + '%';
          if (update.sent === plan.size) status('Validando e registrando o modelo na placa…');
        }
      }
    }
  } finally {
    await reader.cancel();
  }
  if (!complete) throw new Error('A instalação terminou sem confirmação da placa.');
}

el('install').onsubmit = async event => {
  event.preventDefault();
  if (busy || !plan) return;
  const replace = plan.free_slots ? -1 : Number(el('replace').value);
  const code = el('code').value;
  setBusy(true);
  el('progress').hidden = false;
  el('sent').value = 0;
  el('percent').textContent = '0%';
  status('Enviando o modelo. Mantenha esta página aberta.');
  try {
    const response = await fetch('/api/models/install', {
      method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ id: plan.id, replace, code }),
    });
    if (!response.ok) throw new Error((await response.json()).error);
    await installUpdates(response);
    el('sent').value = 100;
    el('percent').textContent = '100%';
    el('inventory').hidden = true;
    status(plan.name + ' instalado. Selecione o modelo no LCD.');
  } catch (error) {
    status(error.message + ' Consulte o espaço para tentar novamente.', true);
  } finally {
    el('install').hidden = true;
    el('code').value = '';
    plan = null;
    setBusy(false);
  }
};
