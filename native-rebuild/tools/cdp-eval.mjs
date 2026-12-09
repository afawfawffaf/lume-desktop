// Minimal CDP client for debugging a running Lume shell.
//
// Usage:
//   node cdp-eval.mjs <port> <expression-file>
//   node cdp-eval.mjs <port> --list
//
// Connects to the first page target, evaluates the expression in it, and prints
// the result. Node 22+ ships a global WebSocket, so there is no dependency.
import { readFileSync } from 'node:fs';

const port = process.argv[2] || '9333';
const arg = process.argv[3];

async function targets() {
  const response = await fetch(`http://127.0.0.1:${port}/json/list`);
  if (!response.ok) throw new Error(`targets: HTTP ${response.status}`);
  return response.json();
}

function connect(url) {
  return new Promise((resolve, reject) => {
    const socket = new WebSocket(url);
    socket.addEventListener('open', () => resolve(socket), { once: true });
    socket.addEventListener('error', () => reject(new Error('websocket failed')), { once: true });
  });
}

// Sends one command and resolves with its result. CDP replies are matched by id.
function command(socket, id, method, params = {}) {
  return new Promise((resolve, reject) => {
    // Long default: a probe that waits on several native round trips is normal here.
    const timer = setTimeout(() => reject(new Error(`${method} timed out`)), 90000);
    const onMessage = event => {
      let message;
      try { message = JSON.parse(event.data); } catch { return; }
      if (message.id !== id) return;
      clearTimeout(timer);
      socket.removeEventListener('message', onMessage);
      if (message.error) reject(new Error(`${method}: ${message.error.message}`));
      else resolve(message.result);
    };
    socket.addEventListener('message', onMessage);
    socket.send(JSON.stringify({ id, method, params }));
  });
}

const list = await targets();
const pages = list.filter(t => t.type === 'page');
if (arg === '--list' || !arg) {
  for (const page of pages) console.log(`${page.title}\t${page.url}\t${page.webSocketDebuggerUrl}`);
  process.exit(0);
}

const expression = readFileSync(arg, 'utf8');
// Prefer the music page when it exists; otherwise the first page.
const music = pages.find(p => p.url.includes('music-page')) || pages[0];
if (!music) {
  console.error('no page target');
  process.exit(1);
}
const socket = await connect(music.webSocketDebuggerUrl);
try {
  const result = await command(socket, 1, 'Runtime.evaluate', {
    expression,
    awaitPromise: true,
    returnByValue: true,
    userGesture: true,
  });
  if (result.exceptionDetails) {
    console.error('EXCEPTION:', result.exceptionDetails.text);
    if (result.exceptionDetails.exception?.description)
      console.error(result.exceptionDetails.exception.description);
    process.exit(1);
  }
  const value = result.result?.value;
  console.log(typeof value === 'string' ? value : JSON.stringify(value, null, 2));
} finally {
  socket.close();
}

