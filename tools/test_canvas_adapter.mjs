// Copyright Comfy Org. All Rights Reserved.
// node --test tools/test_canvas_adapter.mjs (Node 22.15 or newer)
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { registerHooks } from "node:module";
import test from "node:test";

const root = new URL("../Resources/UnrealCanvas/comfy-unreal/", import.meta.url);
const manifest = JSON.parse(readFileSync(new URL("manifest.json", root), "utf8"));
const schema = {
  id: "/Game/Comfy/Restyle.Restyle", label: "Restyle", revision: "r1",
  inputs: [
    { name: "image", label: "Reference", type: "image", file: true },
    { name: "prompt", label: "Prompt", type: "text" },
    { name: "seed", label: "Seed", type: "int" },
    { name: "toggle", label: "Toggle", type: "boolean" },
    { name: "steps", label: "Steps", type: "int" },
  ],
  outputs: [
    { name: "image", node: "11", type: "image" },
    { name: "../caption", node: "21", type: "text" },
  ],
};

let registration;
let node;
const calls = [];
const api = {
  createElement: (type, props, ...children) => ({ type, props, children }),
  useState: initial => [initial, () => {}],
  baseNode: (kind, name, position, pins, params) => ({ kind, name, position, pins, params }),
  pin: (name, dataType, direction, props) => ({ name, dataType, direction, ...props }),
  registerNodeKind: entry => { registration = entry; },
  CheckboxParamInput: "Checkbox", CustomSelect: "Select", ParamRow: "Row",
  sectionHeaderStyle: {}, inputStyle: {}, UNREAL_PYTHON: { python: true },
  useWiredPins: () => ({ inputs: new Set() }),
  useParamHelpers: () => ({
    setPins(pins, { params }) { node.pins = pins; Object.assign(node.params, params); },
    setParam(key, value) { node.params[key] = value; },
  }),
  async runUnrealPython(source, args) {
    assert.match(source, /bridge\.describe\(ARGS\['path'\]\)/);
    assert.equal(args.path, schema.id);
    return { ok: true, value: schema };
  },
  unreal: {
    async job(source, args, options) {
      assert.match(source, /yield from bridge.run\(args, job\)/);
      assert(!source.includes(args.workflow));
      calls.push({ args, options });
      options.onProgress?.({ fraction: 0.5 });
      return { job: "j1", backend: "Desktop", outputs: [
        { name: "image", path: "C:/jobs/a.png" },
        { name: "image", path: "C:/jobs/b.png" },
        { name: "caption", node: "21", path: "C:/jobs/message.txt", text: "Bricks" },
      ] };
    },
  },
};

// The production module imports only these two specifiers from Canvas's import map.
globalThis.canvasMock = api;
const hooks = registerHooks({
  resolve(id, context, next) {
    if (id !== "@merlin/plugin-api" && id !== "react") return next(id, context);
    const mock = "export const { " + Object.keys(api).join(",") + " } = globalThis.canvasMock";
    return { url: "data:text/javascript," + encodeURIComponent(mock), shortCircuit: true };
  },
});
try {
  await import(new URL("dist/index.js", root));
} finally {
  hooks.deregister();
  delete globalThis.canvasMock;
}

function freshNode() {
  return Object.assign(registration.factory(), { params: { schema, backend: "Desktop" } });
}

test("registration, workflow selection, typed pins and spend reset", async () => {
  assert.deepEqual(registration.adapter.handles, manifest.contributes.nodeKinds);
  assert.equal(registration.kind, manifest.contributes.nodeKinds[0]);
  node = registration.factory();
  assert.equal(node.params.allowCredits, false);
  const row = label => registration.editor({ node, canvasId: "c" }).children
    .find(item => item?.props?.label === label).props.children.props;
  await row("Workflow").onChange(schema.id);
  assert.deepEqual(node.pins.map(p => p.dataType),
    ["image", "text", "int", "boolean", "int", "image", "text", "text"]);
  assert.equal(new Set(node.pins.map(p => p.name)).size, node.pins.length);
  row("Allow credits").onChange(true);
  assert.equal(node.params.allowCredits, true);
  row("Backend").onChange("Cloud");
  assert.equal(node.params.allowCredits, false);
});

test("wires override controls, exact scalar values, progress, batch files and text", async () => {
  const card = freshNode();
  card.params.overrides = { input_prompt: "old", input_seed: "9007199254740993" };
  const signal = new AbortController().signal;
  const inputs = { input_image: "C:/cached/a.png", input_prompt: "猫", input_toggle: false, input_steps: 0 };
  const frames = [];
  const result = await registration.adapter.run({ node: card, inputs, signal,
    wiredInputs: new Set(Object.keys(inputs)), onProgress: progress => frames.push(progress) });
  const { args, options } = calls.at(-1);
  assert.deepEqual(args.values, { image: "C:/cached/a.png", prompt: "猫",
    seed: "9007199254740993", toggle: "false", steps: "0" });
  assert.equal(args.backend, "Desktop");
  assert.equal(args.allowCredits, false);
  assert.equal(options.signal, signal);
  assert.deepEqual(frames, [{ fraction: 0.5 }]);
  assert.deepEqual(result.outputFilePaths,
    { "output_image.png": "C:/jobs/a.png", "extra_1.png": "C:/jobs/b.png" });
  assert.deepEqual(result.outputValues, { job: "j1", output__2e__2e__2f_caption: "Bricks" });
});

test("reject live runs, missing upstream values and unsafe integers before submission", async () => {
  const run = opts => registration.adapter.run({ node: freshNode(), inputs: {}, ...opts });
  const before = calls.length;
  await assert.rejects(run({ live: true }), /live loop/);
  await assert.rejects(run({ wiredInputs: new Set(["input_prompt"]) }), /supplied no value/);
  await assert.rejects(run({ inputs: { input_seed: 2 ** 53 } }), /Unexpected value/);
  assert.equal(calls.length, before);
});

test("ignore file overrides and leave seeds, models and other unwired inputs unset", async () => {
  const card = freshNode();
  card.params.overrides = { input_image: "C:/private.webp" };
  await registration.adapter.run({ node: card, inputs: { input_image: "C:/private.webp" },
    wiredInputs: new Set() });
  assert.deepEqual(calls.at(-1).args.values, {});
  await registration.adapter.run({ node: card, inputs: { input_image: "C:/private.webp" } });
  assert.deepEqual(calls.at(-1).args.values, {});
});
