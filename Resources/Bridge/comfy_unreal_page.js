// Copyright Comfy Org. All Rights Reserved.
//
// Comfy for Unreal page bridge. Comfy Studio injects this into its embedded Comfy Cloud page after each load.
//   - reports the signed-in Comfy account, free runs and credits to Unreal (window.ue.comfyunreal.reportaccount),
//     again after every run and once a minute;
//   - runs calls for the plugin (window.__comfyUnreal.call) with the page's own sign-in, so Comfy Cloud
//     works without an API key and the account's token never leaves the page.
// Account actions use the Cloud frontend's own Pinia stores. Only public display fields leave the page.
(() => {
  'use strict';
  const VERSION = 8;
  if (window.__comfyUnreal && window.__comfyUnreal.version === VERSION) {
    window.__comfyUnreal.reportAccount(true);
    return;
  }

  const bridge = () => window.ue && window.ue.comfyunreal;
  const api = () => window.comfyAPI && window.comfyAPI.api && window.comfyAPI.api.api;
  const pinia = () => {
    const root = document.querySelector('#vue-app');
    const app = root && root.__vue_app__;
    return app && app.config && app.config.globalProperties && app.config.globalProperties.$pinia;
  };
  const store = (id) => {
    const p = pinia();
    return p && p._s && p._s.get(id);
  };
  const log = (message) => {
    try { const b = bridge(); if (b) b.log(String(message)); } catch (e) { /* the bridge isn't bound yet */ }
  };
  const describe = (e) => {
    if (!e) return 'Unknown error';
    // PromptExecutionError carries ComfyUI's validation response.
    const r = e.response;
    if (r && (r.error || r.node_errors)) {
      let text = (r.error && (r.error.message || r.error.type)) || e.message || 'The workflow was rejected';
      if (r.error && r.error.details) text += ': ' + r.error.details;
      for (const [node, info] of Object.entries(r.node_errors || {})) {
        for (const err of (info && info.errors) || []) {
          text += `\n  Node ${node} (${info.class_type}): ${err.message} ${err.details || ''}`;
        }
      }
      return text;
    }
    return e.message || String(e);
  };
  const errorText = async (response) => {
    let body = '';
    try { body = await response.text(); } catch (e) { /* no body */ }
    try {
      const json = JSON.parse(body);
      const message = (json.error && (json.error.message || json.error)) || json.message;
      if (message) return `${response.status}: ${message}`;
    } catch (e) { /* not JSON */ }
    return `${response.status} ${response.statusText}${body ? ': ' + body.slice(0, 300) : ''}`;
  };
  const toBase64 = (bytes) => {
    let binary = '';
    const chunk = 0x8000;
    for (let i = 0; i < bytes.length; i += chunk) {
      binary += String.fromCharCode.apply(null, bytes.subarray(i, i + chunk));
    }
    return btoa(binary);
  };
  const fromBase64 = (text) => {
    const binary = atob(text);
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
    return bytes;
  };

  // Account ----------------------------------------------------------------------------------

  const isCloud = () => location.origin === 'https://cloud.comfy.org';
  const label = (v) => typeof v === 'string' ? v : '';
  let lastReport = '';
  let lastSnapshot = '';
  let revision = 0;
  let actionPending = false;
  let workspaceStoreSeen = false;

  function snapshot() {
    const auth = isCloud() && store('auth');
    const team = isCloud() && store('teamWorkspace');
    if (team || (isCloud() && store('workspaceAuth'))) workspaceStoreSeen = true;
    const account = {
      signedIn: auth?.isAuthenticated === true, sessionReady: false,
      workspaceId: '', workspace: '', workspaces: [],
      canSignOut: false, canSwitchWorkspace: false,
    };
    // A cold page can spend several ticks loading IndexedDB and its session
    // cookie. Keep the sidebar in a waiting state until auth has settled.
    if (!account.signedIn && (auth?.isAuthenticated !== false || auth.isInitialized === false || auth.loading)) {
      account.restoring = true;
    }
    if (account.signedIn) {
      const user = auth.sessionUser || auth.currentUser || {};
      account.displayName = label(user.displayName) || label(user.name) || label(auth.currentUser?.displayName);
      account.email = label(auth.userEmail) || label(user.email);
      // Missing stores can mean Cloud is still starting. Only the older account-billing API
      // identifies a page without workspace support, and never once a workspace store appeared.
      const legacy = !workspaceStoreSeen && typeof auth.fetchBalance === 'function';
      const comfy = api();
      const ready = !actionPending && !auth.loading &&
        (auth.isInitialized === true || (legacy && auth.isInitialized == null)) &&
        typeof comfy?.fetchApi === 'function' && typeof comfy.queuePrompt === 'function' &&
        typeof comfy.getJobDetail === 'function';
      if (ready && legacy) account.sessionReady = true;
      if (ready && team?.initState === 'ready' && !team.isSwitching && !team.isFetchingWorkspaces) {
        const inventory = new Map();
        for (const item of Array.isArray(team.workspaces) ? team.workspaces : []) {
          const id = label(item?.id);
          if (!id || inventory.has(id)) continue;
          inventory.set(id, label(item.name) || (item.type === 'personal' ? 'Personal' : id));
        }
        const id = label(team.activeWorkspaceId);
        if (inventory.has(id)) {
          account.sessionReady = true;
          account.workspaces = Array.from(inventory, ([id, name]) => ({ id, name }));
          account.workspaceId = id;
          account.workspace = inventory.get(id);
          account.canSwitchWorkspace = inventory.size > 1 && typeof team.switchWorkspace === 'function';
        }
      }
      account.canSignOut = account.sessionReady && typeof auth.logout === 'function';
    }
    // Identity and transition counters are internal to this page. Never serialize the store or a user object.
    const owner = JSON.stringify([label(auth?.userId), account.email, team?.identityGeneration]);
    const key = JSON.stringify([owner, team?.workspaceTransitionGeneration, account]);
    return { auth, team, account, owner, key };
  }

  function publish(state, force, actionError) {
    const b = bridge();
    if (typeof b?.reportaccount !== 'function') return;
    const text = JSON.stringify({ ...state.account, actionError });
    if (force || text !== lastReport) b.reportaccount(text);
    lastReport = text;
    lastSnapshot = state.key;
  }

  async function readBalance({ auth, team, account }, comfy, current) {
    try {
      const response = await comfy.fetchApi('/features');
      if (response.ok) {
        const features = (await response.json()) || {};
        const free = features.free_tier_balance;
        if (free) {
          account.freeRunsRemaining = Number(free.remaining ?? 0);
          account.freeRunsAllowance = Number(free.allowance ?? 0);
        }
      }
    } catch { /* feature information is optional */ }
    if (!current()) return;

    // Match Cloud's useWorkspaceBilling and CurrentUserPopoverWorkspace. This endpoint's *_micros
    // fields contain US cents. Older responses used *_cents.
    const balanceCents = (balance) => {
      if (!balance) return undefined;
      const value = balance.effective_balance_micros ?? balance.amount_micros ??
        balance.effective_balance_cents ?? balance.amount_cents;
      return Number.isFinite(value) ? value : undefined;
    };
    let cents;
    try {
      const response = await comfy.fetchApi('/billing/balance');
      if (response.ok) cents = balanceCents(await response.json());
    } catch { /* older billing uses the account store */ }
    if (!team && current() && cents === undefined && typeof auth.fetchBalance === 'function') {
      try {
        cents = balanceCents(await auth.fetchBalance());
      } catch { /* never forward authentication errors or response bodies */ }
    }
    if (cents !== undefined) {
      // Comfy credits: 211 per US dollar, rounded as Comfy Cloud shows them.
      account.credits = Math.round((cents * 211) / 100);
    }
  }

  async function reportAccount(force) {
    if (!isCloud()) return;
    const request = ++revision;
    const state = snapshot();
    const comfy = api();
    if (!state.account.sessionReady) {
      publish(state, force);
      return;
    }
    // Clear a previous workspace's balance immediately. Old requests must never overwrite newer state.
    if (state.key !== lastSnapshot) publish(state, true);
    const current = () => request === revision && isCloud() && state.key === snapshot().key;
    await readBalance(state, comfy, current);
    if (current()) publish(state, force);
    else if (request === revision) await reportAccount(false);
  }

  async function accountAction(action, workspaceId) {
    const reject = (message) => {
      ++revision;
      publish(snapshot(), true, message);
      return false;
    };
    if (!isCloud()) return reject('Account actions require https://cloud.comfy.org.');
    if (actionPending) return reject('Another account action is in progress.');
    const { auth, team, account, owner, key } = snapshot();
    if (!account.signedIn) return reject('Sign in to Comfy Cloud first.');
    if (key !== lastSnapshot) return reject('The account changed. Check it before trying again.');
    if (action === 'signOut') {
      if (!account.canSignOut) return reject('Sign-out is unavailable on this page.');
    } else if (action === 'switchWorkspace') {
      if (!account.canSwitchWorkspace || workspaceId === account.workspaceId ||
          !account.workspaces.some((w) => w.id === workspaceId)) {
        return reject('Choose another available workspace.');
      }
    } else return reject('Unknown account action.');

    actionPending = true;
    ++revision;
    try {
      publish(snapshot(), true);
      if (action === 'signOut') await auth.logout();
      else await team.switchWorkspace(workspaceId);
    } catch {
      actionPending = false;
      return reject(action === 'signOut' ? 'Comfy Cloud could not sign out.' : 'Comfy Cloud could not switch workspaces.');
    }
    actionPending = false;
    if (!isCloud()) return reject('The Comfy Cloud page changed during the action.');
    const after = snapshot();
    if (action === 'signOut') {
      if (after.account.signedIn) return reject('Comfy Cloud has not confirmed sign-out.');
    } else {
      if (after.owner !== owner) return reject('The signed-in account changed during the switch.');
      if (after.team?.isSwitching) {
        // Cloud's switchWorkspace reloads the app. Only the replacement page can confirm its active workspace.
        publish(after, true);
        return;
      }
      if (after.account.workspaceId !== workspaceId) return reject('Comfy Cloud has not confirmed the workspace switch.');
    }
    await reportAccount(true);
    return true;
  }

  // Calls from Unreal ------------------------------------------------------------------------

  const jobs = new Map(); // prompt id -> latest progress

  const methods = {
    async objectInfo() {
      const response = await api().fetchApi('/object_info', { cache: 'no-store' });
      if (!response.ok) throw new Error(await errorText(response));
      return await response.json();
    },
    async upload({ name, mime, data }) {
      const form = new FormData();
      form.append('image', new Blob([fromBase64(data)], { type: mime || 'application/octet-stream' }), name);
      form.append('type', 'input');
      form.append('subfolder', 'unreal');
      form.append('overwrite', 'false');
      const response = await api().fetchApi('/upload/image', { method: 'POST', body: form });
      if (!response.ok) throw new Error(await errorText(response));
      return await response.json();
    },
    async queue({ promptJson, workflow }) {
      // queuePrompt calls JSON.stringify. Preserve the original numeric token when that would
      // round a seed or turn a floating-point widget like 8.0 into an integer.
      const prompt = JSON.parse(promptJson, (key, value, context) => {
        if (typeof value === 'number') {
          if (context?.source && typeof JSON.rawJSON === 'function') {
            if (JSON.stringify(value) !== context.source) return JSON.rawJSON(context.source);
          } else if (Number.isInteger(value) && !Number.isSafeInteger(value)) {
            throw new Error('This browser cannot preserve a large integer. Use the API key backend.');
          }
        }
        return value;
      });
      const result = await api().queuePrompt(0, { output: prompt, workflow: workflow || {} });
      if (result.prompt_id) jobs.set(result.prompt_id, null);
      return result;
    },
    async status({ prompt_id }) {
      const detail = await api().getJobDetail(prompt_id);
      const progress = jobs.get(prompt_id) || undefined;
      if (!detail) return { status: 'pending', progress };
      if (detail.status !== 'pending' && detail.status !== 'in_progress') jobs.delete(prompt_id);
      return { status: detail.status, outputs: detail.outputs, execution_error: detail.execution_error, progress };
    },
    async fetch({ filename, subfolder, type }) {
      const query = new URLSearchParams({ filename, subfolder: subfolder || '', type: type || 'output' });
      const response = await api().fetchApi('/view?' + query.toString());
      if (!response.ok) throw new Error(await errorText(response));
      return { data: toBase64(new Uint8Array(await response.arrayBuffer())) };
    },
    async cancel({ prompt_id }) {
      jobs.delete(prompt_id);
      const comfy = api();
      if (typeof comfy.cancelJob === 'function') await comfy.cancelJob(prompt_id);
      else await comfy.interrupt(prompt_id);
      return {};
    },
    async account() {
      await reportAccount(true);
      return {};
    },
  };

  async function call(id, method, args) {
    const b = bridge();
    try {
      const fn = Object.hasOwn(methods, method) && methods[method];
      if (!fn) throw new Error('Unknown bridge method ' + method);
      if (method !== 'account') {
        // Recheck just before dispatch: a workspace can change between polling ticks.
        const state = snapshot();
        if (!state.account.sessionReady || state.key !== lastSnapshot) {
          if (isCloud()) void reportAccount(false);
          throw new Error('The Comfy Cloud session is not ready or has changed. Check your account.');
        }
      }
      const result = await fn(args || {});
      if (b) b.reply(id, true, JSON.stringify(result ?? {}), '');
    } catch (e) {
      if (b) b.reply(id, false, '', describe(e));
    }
  }

  // Wiring -----------------------------------------------------------------------------------

  let listening = false;
  function listen() {
    const comfy = api();
    if (listening || !comfy || typeof comfy.addEventListener !== 'function') return;
    listening = true;
    comfy.addEventListener('progress', (event) => {
      const d = event.detail || {};
      if (jobs.has(d.prompt_id)) jobs.set(d.prompt_id, { value: d.value, max: d.max, node: String(d.node ?? '') });
    });
    // Any finished run, from Unreal or from the graph here, changes free runs or credits.
    const refreshSoon = () => {
      setTimeout(() => reportAccount(false), 1500);
      setTimeout(() => reportAccount(false), 8000);
    };
    for (const name of ['execution_success', 'execution_error', 'execution_interrupted']) {
      comfy.addEventListener(name, refreshSoon);
    }
  }

  window.__comfyUnreal = { version: VERSION, call, reportAccount, accountAction };

  // Watch for sign-in quickly, then keep the account fresh.
  let ticks = 0;
  setInterval(() => {
    listen();
    ticks += 1;
    if (isCloud() && (snapshot().key !== lastSnapshot || ticks % 30 === 0)) {
      reportAccount(false);
    }
  }, 2000);
  window.addEventListener('focus', () => reportAccount(false));
  listen();
  reportAccount(true);
  log(`page bridge ${VERSION} running at ${location.origin}`);
})();
