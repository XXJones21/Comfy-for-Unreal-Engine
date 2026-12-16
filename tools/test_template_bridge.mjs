// node --test tools/test_template_bridge.mjs. All browser APIs are mocked.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const loader = readFileSync(new URL('../Resources/Bridge/comfy_unreal_template.js', import.meta.url), 'utf8');
const local = 'http://127.0.0.1:8188';
const cloud = 'https://cloud.comfy.org';
const encode = (data) => Buffer.from(JSON.stringify(data)).toString('base64');
const example = encode({ nodes: [{ type: 'MarkdownNote' }], links: [] });

function editor({ origin = local, onWait } = {}) {
  const replies = [];
  const loads = [];
  const sideEffects = [];
  const previous = Object.freeze({ path: 'Tatami.json', unsaved: 'Keep my edits' });
  const workflows = {
    tabsRestored: true,
    activeWorkflow: previous,
    createNewTemporary(name, data) {
      return { path: name.replace('.json', ' (2).json'), data };
    },
  };
  const app = {
    extensionManager: { workflow: workflows },
    canvas: { graph: {} },
    async loadGraphData(data, clean, restore, target, options) {
      loads.push({ data, clean, restore, target, options });
      workflows.activeWorkflow = target ?? { path: 'Untitled.json' };
      return workflows.activeWorkflow;
    },
    queuePrompt() { sideEffects.push('queue'); },
    loadApiJson() { sideEffects.push('api prompt'); },
  };
  const window = {
    app,
    ue: { comfyunreal: { reply(...args) { replies.push(args); } } },
  };
  let time = 0;
  const context = {
    window, location: { origin }, URL, atob, TextDecoder,
    fetch() { sideEffects.push('network'); },
    Date: { now: () => time },
    setTimeout(callback, delay) { time += delay; onWait?.(workflows); callback(); },
  };
  async function open(data = example, address = origin + '/') {
    // Use the same expression and argument order as SComfyGraph::OpenTemplate.
    const script = '(' + loader + '\n)(\'' + data + '\', ' + JSON.stringify(address) + ", 'Tatami', 'c1');";
    await vm.runInNewContext(script, context);
    assert.equal(replies.length, 1);
    assert.equal(replies[0][0], 'c1');
    assert.deepEqual(sideEffects, []);
    return replies[0];
  }
  return { app, workflows, previous, loads, open };
}

for (const [id, origin] of [['image_tatami_t2mat', local], ['image_tatami_i2mat', cloud]]) {
  test(id + ' opens the original editor graph in a separate tab without queuing', async () => {
    const json = readFileSync(new URL('../Resources/Templates/' + id + '.json', import.meta.url));
    const page = editor({ origin });
    assert.deepEqual(await page.open(json.toString('base64')), ['c1', true, '{}', '']);
    assert.equal(page.loads.length, 1);
    const { data, clean, restore, target, options } = page.loads[0];
    assert.deepEqual(JSON.parse(JSON.stringify(data)), JSON.parse(json));
    assert.equal(target.data, data);
    assert.equal(target.path, 'Tatami (2).json');
    assert.equal(page.previous.unsaved, 'Keep my edits');
    assert.equal(clean && restore, true);
    assert.equal(options.openSource, 'template');
  });
}

test('Waits for tab restoration and passes UTF-8, subgraphs and embedded text as data', async () => {
  const page = editor({ onWait(store) { store.tabsRestored = true; } });
  page.workflows.tabsRestored = false;
  const data = { nodes: [{ type: 'Note', title: "宇宙'); window.app.queuePrompt(); //" }],
    links: [], definitions: { subgraphs: [{ id: 'nested', nodes: [] }] } };
  assert.equal((await page.open(encode(data)))[1], true);
  assert.deepEqual(JSON.parse(JSON.stringify(page.loads[0].data)), data);
});

test('Older workflow stores request a fresh anonymous tab and never reuse the active filename', async () => {
  const page = editor();
  delete page.workflows.createNewTemporary;
  page.workflows.createTemporary = () => assert.fail('Should not reuse a named workflow');
  assert.equal((await page.open())[1], true);
  assert.equal(page.loads[0].target, null);
});

test('Redirects, bad data, startup timeouts and missing tab support leave the graph alone', async () => {
  for (const kind of ['origin', 'invalid', 'empty', 'startup', 'unsupported', 'same tab']) {
    const page = editor({ origin: kind === 'origin' ? cloud + '.invalid' : cloud });
    if (kind === 'startup') page.workflows.tabsRestored = false;
    if (kind === 'unsupported') delete page.workflows.createNewTemporary;
    if (kind === 'same tab') page.workflows.createNewTemporary = () => page.previous;
    const data = kind === 'invalid' ? 'bad!' : kind === 'empty' ? encode({ nodes: [], links: [] }) : example;
    const [, ok, , error] = await page.open(data, cloud + '/');
    assert.equal(ok, false, kind);
    assert.ok(error);
    assert.deepEqual(page.loads, []);
    assert.equal(page.workflows.activeWorkflow, page.previous);
  }
});

test('Rejected, superseded and throwing loads cannot report success or leak raw errors', async () => {
  for (const result of [false, undefined, 'throw']) {
    const page = editor();
    page.app.loadGraphData = async () => {
      if (result === 'throw') throw new Error('sensitive error');
      return result;
    };
    const [, ok, , error] = await page.open();
    assert.equal(ok, false);
    assert.match(error, /could not open/);
    assert.doesNotMatch(error, /sensitive/);
  }
});
