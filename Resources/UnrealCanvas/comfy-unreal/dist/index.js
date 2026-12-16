// Copyright Comfy Org. All Rights Reserved.
// This ES module is loaded directly by Unreal Canvas. Dependencies come from its import map.
import { createElement as h, useState } from "react";
import {
  baseNode, CheckboxParamInput, CustomSelect, inputStyle, ParamRow, pin, registerNodeKind,
  runUnrealPython, sectionHeaderStyle, unreal, UNREAL_PYTHON, useParamHelpers, useWiredPins,
} from "@merlin/plugin-api";

/**
 * @typedef {import("@merlin/plugin-api").PinDataType} PinType
 * @typedef {{ id: string, label: string }} Workflow
 * @typedef {{ workflows: Workflow[], active: string, profiles: string[] }} Catalog
 * @typedef {{ name: string, label: string, type: PinType, file: boolean, options: string[], tip: string, hint: string }} Input
 * @typedef {{ name: string, node: string, type: PinType }} Output
 * @typedef {Workflow & { revision: string, inputs: Input[], outputs: Output[] }} Schema
 * @typedef {{ schema?: Schema, backend?: string, allowCredits?: boolean, overrides?: Record<string, string> }} Params
 * @typedef {{ job: string, backend: string, outputs: {name: string, node: string, path: string, text?: string}[] }} Job
 */

const kind = "comfyunreal.workflow";
const title = "Run Comfy Workflow";
const jobPin = () => pin("job", "text", "output", { label: "Comfy job ID" });
/** @param {Input} field */
const inputKey = field => "input_" + field.name;
// Canvas resolves files by filename stem. Escape arbitrary workflow names, including separators.
/** @param {Output} field */
const outputKey = field => "output_" + field.name.replace(/[^a-zA-Z0-9]/gu,
  c => "_" + c.codePointAt(0)?.toString(16) + "_");

/** @param {Schema} schema */
function pinsFor(schema) {
  return [
    ...schema.inputs.map(field => pin(inputKey(field), field.type, "input", {
      label: field.label, optional: true, systemManaged: true,
    })),
    ...schema.outputs.map(field => pin(outputKey(field), field.type, "output", {
      label: field.name, systemManaged: true,
    })),
    jobPin(),
  ];
}

// All script bodies are fixed. Canvas sends the workflow selection and user inputs as JSON.
const listScript = "import comfy_unreal_canvas as bridge\nemit(bridge.catalog())";
const describeScript = "import comfy_unreal_canvas as bridge\nemit(bridge.describe(ARGS['path']))";
const jobScript = `
def run(args, job):
    import comfy_unreal_canvas as bridge
    return (yield from bridge.run(args, job))
`;

/**
 * @template T
 * @param {string} script
 * @param {object} [args]
 * @returns {Promise<T>}
 */
async function query(script, args = {}) {
  const result = await runUnrealPython(script, args, { outsideUndo: true });
  if (!result.ok || !result.value) {
    throw new Error(result.error || "Check that Comfy for Unreal is enabled in the connected editor.");
  }
  return /** @type {T} */ (result.value);
}

/** @param {import("@merlin/plugin-api").AdapterRunInput} input */
function requestFor({ node, inputs, wiredInputs, live }) {
  if (live) throw new Error("Run Comfy Workflow cannot run in a live loop.");
  const { schema, backend, allowCredits, overrides = {} } = /** @type {Params} */ (node.params);
  if (!schema) throw new Error("Choose a Comfy workflow in the Inspector.");
  const values = new Map();
  const wired = [];
  for (const field of schema.inputs) {
    const key = inputKey(field);
    // Without wiring evidence an untrusted saved value must never trigger a file upload.
    const connected = wiredInputs?.has(key) ?? (!field.file && inputs[key] != null);
    let value;
    if (connected) {
      value = inputs[key];
      if (value == null || (field.file && !value)) {
        throw new Error(field.label + " is connected but supplied no value.");
      }
      wired.push(field.name);
    } else if (!field.file && Object.hasOwn(overrides, key)) {
      value = overrides[key];
    } else {
      continue; // Let Unreal choose the current workflow default, seed or model.
    }
    if (!["string", "number", "boolean"].includes(typeof value) ||
        (typeof value === "number" && (!Number.isFinite(value) ||
         (field.type === "int" && !Number.isSafeInteger(value))))) {
      throw new Error("Unexpected value for " + field.label + ".");
    }
    values.set(field.name, String(value));
  }
  return { workflow: schema.id, revision: schema.revision, backend: backend || "",
    allowCredits: allowCredits === true, wired, values: Object.fromEntries(values) };
}

/**
 * @param {Schema} schema
 * @param {Job} result
 * @param {ReadonlySet<string> | undefined} wiredOutputs
 */
function canvasResult(schema, result, wiredOutputs) {
  /** @type {Record<string, string>} */
  const outputFilePaths = {};
  /** @type {Record<string, string>} */
  const outputValues = { job: result.job };
  const seen = new Set();
  for (const [index, file] of result.outputs.entries()) {
    const field = schema.outputs.find(f => f.name === file.name) ??
      schema.outputs.find(f => f.node && f.node === file.node);
    const key = field && outputKey(field);
    const primary = key && !seen.has(key);
    if (primary) seen.add(key);
    if (primary && field.type === "text" && typeof file.text === "string") {
      outputValues[key] = file.text;
    } else {
      // Preserve all batch members, with only the first feeding a scalar pin.
      const extension = file.path.match(/\.[a-z0-9]{1,12}$/i)?.[0] || ".bin";
      outputFilePaths[(primary ? key : "extra_" + index) + extension] = file.path;
    }
  }
  for (const field of schema.outputs) {
    if (wiredOutputs?.has(outputKey(field)) && !seen.has(outputKey(field))) {
      throw new Error("Comfy job " + result.job + " returned no " + field.name + " output.");
    }
  }
  return { outputFilePaths, outputValues, metadata: { job: result.job, backend: result.backend } };
}

/** @type {import("@merlin/plugin-api").NodeAdapter} */
const adapter = {
  handles: [kind],
  async run(input) {
    const args = requestFor(input);
    const result = await unreal.job(jobScript, args, {
      label: title, signal: input.signal, onProgress: input.onProgress,
    });
    return canvasResult(/** @type {Schema} */ (input.node.params.schema),
      /** @type {Job} */ (result), input.wiredOutputs);
  },
};

/** @param {{ field: Input, value?: string, onChange: (value?: string) => void }} props */
function InputControl({ field, value, onChange }) {
  if (field.file) return h("span", {}, "Connect " + field.type + " pin");
  if (field.type === "boolean" || field.options.length) {
    const options = field.type === "boolean" ? ["true", "false"] : field.options;
    return h(CustomSelect, {
      value: value ?? "", onChange: next => onChange(next || undefined),
      "aria-label": field.label,
      options: [{ value: "", label: field.hint || "Workflow default" },
        ...options.filter(Boolean).map(item => ({ value: item, label: item }))],
    });
  }
  return h(field.type === "text" ? "textarea" : "input", {
    style: inputStyle, value: value ?? "", placeholder: field.hint || "Workflow default",
    "aria-label": field.label,
    onChange: /** @param {import("react").ChangeEvent<HTMLInputElement | HTMLTextAreaElement>} event */
      event => onChange(event.target.value || undefined),
  });
}

/** @param {import("@merlin/plugin-api").NodeEditorProps} props */
function WorkflowEditor({ node, canvasId }) {
  const { setParam, setPins, readOnly } = useParamHelpers(canvasId, node.id, node.pins);
  const { inputs } = useWiredPins(canvasId, node);
  const { schema, backend, overrides = {}, allowCredits } = /** @type {Params} */ (node.params);
  const [catalog, setCatalog] = useState(/** @type {Catalog | null} */ (null));
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const disabled = busy || readOnly;

  /** @param {string | undefined} path @param {boolean} refresh */
  async function load(path, refresh) {
    setBusy(true);
    setError("");
    try {
      if (refresh) setCatalog(await query(listScript));
      if (!path) return;
      /** @type {Schema} */
      const next = await query(describeScript, { path });
      /** @type {Params} */
      const params = { schema: next };
      if (schema?.id !== path) params.overrides = {};
      if (schema?.revision !== next.revision || schema?.id !== path) params.allowCredits = false;
      setPins(pinsFor(next), { params, label: "Set Comfy workflow" });
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  }

  const workflows = catalog?.workflows ?? (schema ? [schema] : []);
  const profiles = catalog?.profiles ?? (backend ? [backend] : []);
  return h("div", { style: { display: "grid", gap: 6 } },
    h("button", { type: "button", style: inputStyle, disabled,
      onClick: () => load(schema?.id, true) }, busy ? "Reading Unreal…" : "Refresh workflows and pins"),
    error && h("div", { role: "alert", style: { color: "#ffab89" } }, error),
    h(ParamRow, { label: "Workflow", children: h(CustomSelect, {
      value: schema?.id ?? "", disabled: disabled || !workflows.length,
      options: [{ value: "", label: "Choose workflow", disabled: true },
        ...workflows.map(w => ({ value: w.id, label: w.label, title: w.id }))],
      searchable: true, "aria-label": "Comfy workflow", onChange: path => load(path, false),
    }) }),
    h(ParamRow, { label: "Backend", children: h(CustomSelect, {
      value: backend || "", disabled,
      options: [{ value: "", label: "Active" + (catalog ? " (" + catalog.active + ")" : "") },
        ...profiles.map(name => ({ value: name, label: name }))],
      "aria-label": "Comfy backend", onChange: value => {
        setParam("backend", value);
        setParam("allowCredits", false);
      },
    }) }),
    h(ParamRow, { label: "Allow credits", tooltip: "Permit paid Comfy runs on this card.",
      children: h(CheckboxParamInput, { checked: allowCredits === true, ariaLabel: "Allow Comfy credits",
        onChange: value => { if (!disabled) setParam("allowCredits", value); } }) }),
    schema && h("div", { style: sectionHeaderStyle }, "Workflow inputs"),
    ...((schema?.inputs || []).map(field => {
      const key = inputKey(field);
      const wired = inputs.has(key);
      return h(ParamRow, { key, label: field.label, tooltip: field.tip, muted: wired || disabled,
        children: wired ? "Connected" : h(InputControl, {
          field, value: overrides[key], onChange: value => {
            if (disabled) return;
            const next = { ...overrides };
            if (value === undefined) delete next[key];
            else next[key] = value;
            setParam("overrides", next);
          },
        }) });
    })));
}

/** @type {import("@merlin/plugin-api").PinDataType[]} */
const media = ["image", "video", "mesh", "audio", "file", "text"];

registerNodeKind({
  kind,
  meta: {
    label: title,
    color: "#4d8284",
    category: "Generate",
    description: "Run a workflow from Comfy for Unreal and pass its results to other cards.",
    requiresUnreal: UNREAL_PYTHON,
  },
  factory: (position = { x: 0, y: 0 }) =>
    baseNode(kind, title, position, [jobPin()], { backend: "", allowCredits: false }),
  paletteShape: { inputs: [...media, "int", "float", "boolean", "choice"], outputs: media },
  traits: { isGeneration: true, maySpend: true },
  adapter,
  editor: WorkflowEditor,
});
