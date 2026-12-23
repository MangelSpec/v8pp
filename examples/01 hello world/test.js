const assert = require('node:assert/strict');
const { once } = require('node:events');
const { Worker } = require('node:worker_threads');

async function loadInWorker() {
  const worker = new Worker(require.resolve('./hello.js'), { stdout: true });
  let output = '';
  worker.stdout.setEncoding('utf8');
  worker.stdout.on('data', chunk => { output += chunk; });
  const [[code]] = await Promise.all([once(worker, 'exit'), once(worker.stdout, 'end')]);
  assert.equal(code, 0);
  assert.equal(output, 'world\n');
}

// The second environment loads the addon after the first has been disposed.
loadInWorker().then(loadInWorker).catch(error => {
  console.error(error);
  process.exitCode = 1;
});
