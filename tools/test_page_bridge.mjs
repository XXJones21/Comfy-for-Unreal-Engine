// Run with node --test tools/test_page_bridge.mjs (Node 22+). No account or network required.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const script = readFileSync(new URL('../Resources/Bridge/comfy_unreal_page.js', import.meta.url), 'utf8');

test('Page queue preserves numeric tokens and releases completed progress', async () => {
  const { events, replies, posts, call } = mockPage();
  const promptJson = '{"1":{"inputs":{"seed":9007199254740993,"gain":8.0,"ref":["2",0],"value":1.25}}}';
  await call('submit', 'queue', { promptJson });
  assert.equal(posts[0], promptJson);
  events.progress({ detail: { prompt_id: 'a1', value: 1, max: 5 } });
  await call('finish', 'status', { prompt_id: 'a1' });
  assert.equal(replies.finish.result.progress.value, 1);
  events.progress({ detail: { prompt_id: 'a1', value: 2, max: 5 } });
  await call('refresh', 'status', { prompt_id: 'a1' });
  assert.equal(replies.refresh.result.progress, undefined);
});

const flush = () => new Promise((resolve) => setImmediate(resolve));
const ok = (body) => ({ ok: true, json: async () => body });

function mockPage({ origin = 'https://cloud.comfy.org', billing, authOverrides, teamOverrides, noTeam = false } = {}) {
  const reports = [];
  const actions = [];
  const reads = [];
  const events = {};
  const replies = {};
  const posts = [];
  const auth = {
    isAuthenticated: true,
    isInitialized: true,
    userId: 'private-id',
    sessionUser: { name: 'Artist', email: 'artist@example.test', secret: 'private-session' },
    async logout() { actions.push('logout'); this.isAuthenticated = false; },
    ...authOverrides,
  };
  const team = {
    workspaces: [
      { id: 'personal', name: 'My space', type: 'personal' },
      { id: 'team', name: 'Studio', members: ['private-member'] },
      { id: 'team', name: 'Duplicate' },
      { id: null, name: 'Invalid' },
    ],
    activeWorkspaceId: 'personal', initState: 'ready', identityGeneration: 1, workspaceTransitionGeneration: 1,
    async switchWorkspace(id) {
      actions.push(id);
      this.workspaceTransitionGeneration++;
      this.activeWorkspaceId = id;
    },
    ...teamOverrides,
  };
  const stores = new Map([['auth', auth]]);
  if (!noTeam) stores.set('teamWorkspace', team);
  const api = {
    addEventListener(name, callback) { events[name] = callback; },
    queuePrompt(_position, body) {
      posts.push(JSON.stringify(body.output));
      return { prompt_id: 'a1' };
    },
    getJobDetail() { return { status: 'completed', outputs: {} }; },
    async fetchApi(path) {
      reads.push(path);
      if (path === '/features') return ok({ free_tier_balance: { remaining: 3, allowance: 5 } });
      if (path === '/billing/balance') return billing ? billing(team.activeWorkspaceId) :
        ok({ effective_balance_micros: 100, amount_micros: 500, amount_cents: 999 });
      throw new Error('Unexpected request');
    },
  };
  const window = {
    comfyAPI: { api: { api } },
    ue: { comfyunreal: {
      reportaccount(json) { reports.push(JSON.parse(json)); },
      reply(id, ok, json, error) { replies[id] = { ok, result: json && JSON.parse(json), error }; },
    } },
    addEventListener() {},
  };
  const root = { __vue_app__: { config: { globalProperties: { $pinia: { _s: stores } } } } };
  const location = { origin };
  let tick;
  vm.runInNewContext(script, {
    window, document: { querySelector: (selector) => selector === '#vue-app' ? root : null },
    location, setInterval(callback) { tick = callback; },
  });
  return { auth, team, stores, location, actions, reads, reports, tick, last: () => reports.at(-1),
    events, replies, posts, api, call: window.__comfyUnreal.call, act: window.__comfyUnreal.accountAction };
}

test('Restoring a browser profile waits for Cloud auth and workspaces before enabling jobs', async () => {
  const page = mockPage({ authOverrides: { isAuthenticated: false, isInitialized: false } });
  assert.equal(page.last().restoring, true);
  assert.equal(page.last().sessionReady, false);
  assert.deepEqual(page.reads, []);
  page.stores.delete('auth');
  page.tick();
  assert.equal(page.last().restoring, true);
  page.stores.set('auth', page.auth);
  Object.assign(page.auth, { isAuthenticated: true, isInitialized: true });
  page.team.initState = 'loading';
  page.tick();
  await page.call('early', 'queue', { promptJson: '{}' });
  assert.equal(page.replies.early.ok, false);
  assert.deepEqual(page.posts, []);
  page.team.activeWorkspaceId = 'team';
  page.team.initState = 'ready';
  page.tick();
  await flush();
  assert.equal(page.last().workspaceId, 'team');
  assert.equal(page.last().sessionReady, true);
  assert.equal(page.last().restoring, undefined);
  assert.deepEqual(page.actions, []);
});

test('An expired session allows login after the page finishes restoring', async () => {
  const page = mockPage({ authOverrides: { isAuthenticated: false, loading: true } });
  assert.equal(page.last().restoring, true);
  page.auth.loading = false;
  page.tick();
  assert.equal(page.last().restoring, undefined);
  assert.equal(page.last().signedIn, false);
  assert.equal(page.last().sessionReady, false);
});

test('Cloud account exposes only display fields and uses the official switch and logout actions', async () => {
  const page = mockPage();
  await flush();
  assert.deepEqual(page.actions, []);
  assert.deepEqual(page.reads, ['/features', '/billing/balance']);
  assert.deepEqual(page.last(), {
    signedIn: true, sessionReady: true, displayName: 'Artist', email: 'artist@example.test', credits: 211,
    freeRunsRemaining: 3, freeRunsAllowance: 5,
    workspaceId: 'personal', workspace: 'My space', canSignOut: true, canSwitchWorkspace: true,
    workspaces: [{ id: 'personal', name: 'My space' }, { id: 'team', name: 'Studio' }],
  });
  assert.equal(await page.act('switchWorkspace', 'team'), true);
  assert.equal(page.last().workspace, 'Studio');
  assert.equal(await page.act('signOut'), true);
  assert.deepEqual(page.actions, ['team', 'logout']);
  assert.deepEqual(page.last(), {
    signedIn: false, sessionReady: false, workspaceId: '', workspace: '', workspaces: [],
    canSignOut: false, canSwitchWorkspace: false,
  });
  assert.equal(await page.act('signOut'), false);
  assert.match(page.last().actionError, /sign in/i);
  assert.doesNotMatch(JSON.stringify(page.reports), /private-/);
});

test('An official Cloud reload stays unconfirmed and disables controls until the new workspace is ready', async () => {
  const page = mockPage({ teamOverrides: { async switchWorkspace() { this.isSwitching = true; } } });
  await flush();
  assert.equal(await page.act('switchWorkspace', 'team'), undefined);
  assert.equal(page.last().sessionReady, false);
  assert.equal(page.last().workspaceId, '');
  assert.equal(page.last().credits, undefined);
  assert.equal(page.last().canSwitchWorkspace, false);
  assert.equal(page.last().canSignOut, false);
  assert.equal(await page.act('signOut'), false);
  Object.assign(page.team, { isSwitching: false, initState: 'loading', activeWorkspaceId: 'team' });
  page.tick();
  await flush();
  assert.equal(page.last().workspaceId, '');
  page.team.initState = 'ready';
  page.tick();
  await flush();
  assert.equal(page.last().workspaceId, 'team');
  assert.equal(page.last().sessionReady, true);
  assert.equal(page.last().actionError, undefined);
  assert.equal(page.last().canSwitchWorkspace, true);
});

test('Local and lookalike pages cannot disclose accounts or perform account actions', async () => {
  for (const origin of ['http://cloud.comfy.org', 'https://cloud.comfy.org.evil.test', 'http://localhost:8188']) {
    const page = mockPage({ origin });
    page.tick();
    await flush();
    assert.deepEqual(page.reports, []);
    assert.equal(await page.act('signOut'), false);
    assert.equal(await page.act('switchWorkspace', 'team'), false);
    assert.match(page.last().actionError, /require https/);
    assert.equal(page.last().signedIn, false);
    assert.deepEqual(page.reads, []);
    assert.deepEqual(page.actions, []);
    assert.doesNotMatch(JSON.stringify(page.reports), /Artist|private-|Studio/);
  }
});

test('Invalid, stale, missing or failed actions report errors without leaking raw auth errors', async () => {
  const page = mockPage();
  await flush();
  for (const args of [['switchWorkspace', 'unknown'], ['switchWorkspace', 'personal'], ['logout'], ['__proto__']]) {
    assert.equal(await page.act(...args), false);
    assert.ok(page.last().actionError);
  }
  page.team.identityGeneration++;
  assert.equal(await page.act('switchWorkspace', 'team'), false);
  assert.match(page.last().actionError, /changed/);
  assert.deepEqual(page.actions, []);
  page.auth.logout = undefined;
  page.team.switchWorkspace = undefined;
  page.tick();
  await flush();
  assert.equal(page.last().canSwitchWorkspace, false);
  assert.equal(page.last().canSignOut, false);
  assert.equal(await page.act('signOut'), false);
  assert.equal(await page.act('switchWorkspace', 'team'), false);
  page.auth.logout = async () => { throw new Error('private-auth-error'); };
  page.team.switchWorkspace = async () => {};
  page.tick();
  await flush();
  assert.equal(await page.act('signOut'), false);
  assert.match(page.last().actionError, /could not sign out/);
  assert.equal(await page.act('switchWorkspace', 'team'), false);
  assert.match(page.last().actionError, /not confirmed/);
  assert.doesNotMatch(JSON.stringify(page.reports), /private-/);
});

test('Late balance responses never repopulate a switched or signed-out account', async () => {
  for (const action of ['switchWorkspace', 'signOut']) {
    const delayed = Promise.withResolvers();
    const page = mockPage({ billing: (id) => id === 'personal' ? delayed.promise : ok({ amount_micros: 50 }) });
    await flush();
    assert.equal(page.reads.at(-1), '/billing/balance');
    assert.equal(await page.act(action, 'team'), true);
    const latest = page.last();
    delayed.resolve(ok({ amount_micros: 900 }));
    await flush();
    assert.equal(page.last(), latest);
    assert.equal(page.last().credits, action === 'signOut' ? undefined : 106);
  }
});

test('Concurrent actions and identity changes while switching are handled without stale confirmation', async () => {
  const pending = Promise.withResolvers();
  const page = mockPage({ teamOverrides: { async switchWorkspace() { await pending.promise; } } });
  await flush();
  const first = page.act('switchWorkspace', 'team');
  assert.equal(page.last().sessionReady, false);
  await page.call('pending', 'queue', { promptJson: '{}' });
  assert.equal(page.replies.pending.ok, false);
  assert.deepEqual(page.posts, []);
  assert.equal(await page.act('signOut'), false);
  assert.match(page.last().actionError, /in progress/);
  assert.deepEqual(page.actions, []);
  page.auth.isAuthenticated = false;
  page.tick();
  assert.equal(page.last().signedIn, false);
  pending.resolve();
  assert.equal(await first, false);
  assert.match(page.last().actionError, /changed/);
  assert.equal(page.last().signedIn, false);
});

test('Cloud waits for the workspace and API before granting any job call', async () => {
  const page = mockPage({ noTeam: true });
  assert.equal(page.last().signedIn, true);
  assert.equal(page.last().sessionReady, false);
  for (const method of ['objectInfo', 'queue', 'status', 'upload', 'fetch', 'cancel']) {
    await page.call(method, method, { promptJson: '{}' });
    assert.equal(page.replies[method].ok, false);
    assert.match(page.replies[method].error, /session is not ready/);
  }
  page.stores.set('teamWorkspace', page.team);
  for (const value of [
    { initState: 'loading' },
    { initState: 'error' },
    { initState: 'ready', activeWorkspaceId: 'unknown' },
    { activeWorkspaceId: 'team', isFetchingWorkspaces: true },
  ]) {
    Object.assign(page.team, value);
    await page.call('refresh', 'account');
    assert.equal(page.replies.refresh.ok, true);
    assert.equal(page.last().sessionReady, false);
    assert.equal(page.last().workspaceId, '');
  }
  page.team.isFetchingWorkspaces = false;
  const queuePrompt = page.api.queuePrompt;
  delete page.api.queuePrompt;
  page.tick();
  assert.equal(page.last().sessionReady, false);
  assert.deepEqual(page.reads, []);
  assert.deepEqual(page.posts, []);
  page.api.queuePrompt = queuePrompt;
  page.tick();
  await flush();
  assert.equal(page.last().sessionReady, true);
  await page.call('submit', 'queue', { promptJson: '{}' });
  assert.equal(page.replies.submit.ok, true);
  assert.deepEqual(page.posts, ['{}']);
});

test('Auth loading clears prior credits, invalidates in-flight billing and blocks jobs before the next tick', async () => {
  const delayed = Promise.withResolvers();
  let reads = 0;
  const page = mockPage({ billing: () => ++reads === 1 ? ok({ amount_micros: 100 }) : delayed.promise });
  await flush();
  assert.equal(page.last().credits, 211);
  const refresh = page.call('refresh', 'account');
  await flush();
  assert.equal(reads, 2);
  page.auth.loading = true;
  await page.call('submit', 'queue', { promptJson: '{}' });
  assert.equal(page.replies.submit.ok, false);
  assert.deepEqual(page.posts, []);
  delayed.resolve(ok({ amount_micros: 200 }));
  await refresh;
  assert.equal(page.last().signedIn, true);
  assert.equal(page.last().sessionReady, false);
  assert.equal(page.last().credits, undefined);
  assert.equal(page.last().freeRunsRemaining, undefined);
  assert.equal(page.last().canSignOut, false);
  page.auth.loading = false;
  page.auth.isInitialized = false;
  await page.call('refresh', 'account');
  assert.equal(page.last().sessionReady, false);
  assert.equal(reads, 2);
  page.auth.isInitialized = true;
  page.tick();
  await flush();
  assert.equal(page.last().sessionReady, true);
  assert.equal(page.last().credits, 422);
  page.team.activeWorkspaceId = 'team';
  await page.call('stale', 'queue', { promptJson: '{}' });
  assert.equal(page.replies.stale.ok, false);
  assert.deepEqual(page.posts, []);
});

test('Legacy account billing works only when workspace support is absent', async () => {
  const page = mockPage({
    noTeam: true, billing: () => ({ ok: false }),
    authOverrides: { async fetchBalance() { return { amount_cents: 200 }; } },
  });
  await flush();
  assert.equal(page.last().sessionReady, true);
  assert.equal(page.last().credits, 422);
  assert.equal(page.last().canSignOut, true);
  assert.equal(page.last().canSwitchWorkspace, false);
  page.stores.set('workspaceAuth', {});
  page.tick();
  assert.equal(page.last().sessionReady, false);
  assert.equal(page.last().credits, undefined);
  page.stores.delete('workspaceAuth');
  await page.call('submit', 'queue', { promptJson: '{}' });
  assert.equal(page.replies.submit.ok, false);
  assert.deepEqual(page.posts, []);
});
