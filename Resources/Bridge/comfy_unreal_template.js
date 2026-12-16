// Copyright Comfy Org. All Rights Reserved.
// SComfyGraph invokes this expression once per explicit template request, on local ComfyUI or Cloud.
async function openTemplate(encoded, frontendUrl, title, callId) {
  'use strict';
  const bridge = window.ue?.comfyunreal;
  if (typeof bridge?.reply !== 'function') return;
  const fail = (message) => bridge.reply(callId, false, '', message);
  let graph;
  try {
    const expected = new URL(frontendUrl);
    if (!['http:', 'https:'].includes(expected.protocol) || expected.origin !== location.origin) {
      return fail('Return to the selected ComfyUI graph editor and reopen this template.');
    }
    const bytes = Uint8Array.from(atob(encoded), (c) => c.charCodeAt(0));
    graph = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
    if (!Array.isArray(graph?.nodes) || !graph.nodes.length || !Array.isArray(graph.links)) {
      return fail('The packaged template is not a ComfyUI editor workflow.');
    }
  } catch {
    return fail('Could not read the packaged template or its ComfyUI address.');
  }

  // A page load can finish before ComfyUI has restored the user's tabs. Never race startup or
  // fall back to clearing the canvas, inserting individual nodes or submitting an API prompt.
  try {
    const deadline = Date.now() + 30000;
    while (Date.now() < deadline) {
      const app = window.app || window.comfyAPI?.app?.app;
      const workflows = app?.extensionManager?.workflow || app?.workflowManager;
      if (app?.canvas?.graph && typeof app.loadGraphData === 'function' && workflows &&
          (workflows.tabsRestored === true || (workflows.tabsRestored == null && workflows.activeWorkflow)) &&
          !workflows.isBusy) {
        // Passing the same filename twice can replace the active temporary workflow. Use a fresh
        // temporary path, or the anonymous new-tab path on older versions of the workflow store.
        const previous = workflows.activeWorkflow;
        let target = null;
        if (typeof workflows.createNewTemporary === 'function') {
          target = workflows.createNewTemporary(title + '.json', graph);
          if (!target || target === previous) return fail('ComfyUI could not create a new workflow tab.');
        } else if (typeof workflows.createTemporary !== 'function') {
          return fail('This ComfyUI version does not support opening a separate workflow tab.');
        }
        const loaded = await app.loadGraphData(graph, true, true, target, { openSource: 'template' });
        const active = workflows.activeWorkflow;
        if (loaded === false || !active || active === previous || (target && (!loaded || active.path !== target.path))) {
          return fail('ComfyUI could not open the template. Check the Graph view for details.');
        }
        return bridge.reply(callId, true, '{}', '');
      }
      await new Promise((resolve) => setTimeout(resolve, 250));
    }
    return fail('ComfyUI did not finish starting. Check the connection or sign in, then reopen the template.');
  } catch {
    return fail('ComfyUI could not open the template. Check the Graph view for details.');
  }
}
