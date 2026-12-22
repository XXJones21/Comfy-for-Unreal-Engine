// Run with node --test tools/test_mac_login.mjs. All services and users are fixtures.
import assert from 'node:assert/strict';
import { createHash, webcrypto } from 'node:crypto';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const read = file => readFileSync(new URL('../Resources/Bridge/' + file, import.meta.url), 'utf8');
const login = read('comfy_unreal_mac_login.js');
const firebase = read('firebase_signin.js');
const origin = 'https://cloud.comfy.org';
const code = 'dlc_' + 'x'.repeat(43);
const grant = { code, poll_interval: 1, expires_in: 1800 };
const complete = { status: 'complete', custom_token: 'test-secret' };
const pending = { status: 'pending' };

function make({ responses = [grant, pending, complete], site = origin, child = false, realSdk = false } = {}) {
  const requests = [], events = [], changes = [], sessions = [], handlers = {};
  const auth = { isAuthenticated: false };
  const config = { apiKey: 'fixture-only', appId: 'fixture-app', projectId: 'example' };
  const location = { origin: site, pathname: '/cloud/login', replace: url => changes.push(url), protocol: 'https:' };
  const root = { __vue_app__: { config: { globalProperties: { $pinia: { _s: new Map([['auth',auth]]) } } } } };
  const data = new Map();
  const env = {
    location, navigator: { userAgent: 'Mac test', onLine: true }, URL, URLSearchParams, crypto: webcrypto, TextEncoder,
    AbortController, btoa, atob, Headers, Response, Request, console,
    __CONFIG__: { firebase_config: config },
    ue: { comfyunreal: { browserlogin: (...args) => events.push(args) } },
    localStorage: { getItem:k=>data.get(k) ?? null, setItem:(k,v)=>data.set(k,v), removeItem:k=>data.delete(k) },
    addEventListener(key, fn) { handlers[key] = fn; }, removeEventListener(key) { delete handlers[key]; },
    document: { querySelector: () => root, addEventListener(key, fn) { handlers[key] = fn; }, removeEventListener(key) { delete handlers[key]; } },
    setTimeout: (fn, ms) => ms < 10000 ? setImmediate(fn) : 0, clearTimeout: id => clearImmediate(id),
    async fetch(url, opts) {
      requests.push([url, opts]);
      if (url.startsWith('https://identitytoolkit.googleapis.com/')) {
        const body = url.includes('signInWithCustomToken') ?
          { idToken:'fixture-id',refreshToken:'fixture-refresh',expiresIn:'3600',localId:'fixture-user' } :
          { users:[{localId:'fixture-user',email:'test@example.test',providerUserInfo:[]}] };
        return new Response(JSON.stringify(body), { status:200, headers:{'Content-Type':'application/json'} });
      }
      const res = responses.shift();
      if (!res) throw new Error('Unexpected request');
      if (typeof res === 'number') return { ok: false, status: res };
      return { ok: true, json: async () => typeof res === 'function' ? res() : res };
    },
  };
  env.window = env.self = env;
  env.top = child ? {} : env;
  env.finish = async (_config, token, active) => { assert.ok(active()); sessions.push(token); };
  vm.runInNewContext('(()=>{\n' + (realSdk ? firebase : '') + '\n;' + login + "('page', " + (realSdk ? 'ComfyFirebase.finish' : 'finish') + ", '1.2.3');})()", env);
  return { api:env.__comfyMacLogin, stores:root.__vue_app__.config.globalProperties.$pinia._s, handlers, requests, events, sessions, changes, auth, data, location,
    phases:()=>events.map(event => event[1]) };
}

test('Desktop code binds the system browser to a per-attempt S256 verifier kept in Cloud', async () => {
  const p = make();
  await Promise.all([p.api.start(), p.api.start()]);
  assert.deepEqual(p.phases(), ['ready','starting','open','finishing']);
  assert.deepEqual(p.events[2], ['page','open',code]);
  assert.equal(p.requests.length,3);
  const [create, exchange] = p.requests;
  assert.equal(create[0],origin + '/api/auth/desktop-login-codes');
  assert.equal(JSON.parse(create[1].body).app_version, 'unreal-1.2.3');
  assert.equal(exchange[0],create[0] + '/exchange');
  for (const [,opts] of p.requests) {
    assert.equal(opts.redirect,'error');
    assert.equal(opts.credentials,'omit');
    assert.equal(opts.method,'POST');
  }
  const verifier = JSON.parse(exchange[1].body).code_verifier;
  assert.match(verifier,/^[\w-]{43}$/);
  assert.equal(JSON.parse(create[1].body).code_challenge,createHash('sha256').update(verifier).digest('base64url'));
  assert.ok(!JSON.stringify(p.events).includes(verifier));
  assert.ok(!JSON.stringify(p.events).includes(complete.custom_token));
  assert.deepEqual(p.sessions,[complete.custom_token]);
  assert.deepEqual(p.changes,[origin + '/']);
});

test('Wrong origins and subframes never install. An existing account is not replaced', async () => {
  assert.equal(make({ site: origin + '.example.test' }).api, undefined);
  assert.equal(make({ child: true }).api, undefined);
  const p=make();
  p.auth.isAuthenticated=true;
  await p.api.start();
  assert.equal(p.requests.length,0);
});

test('Changing account, navigating or cancelling discards a late exchange', async () => {
  for (const stop of [p=>p.api.cancel(), p=>p.handlers.pagehide(), p=>{ p.auth.isAuthenticated=true; }]) {
    const p=make({responses:[grant,()=>{ stop(p); return complete; }]});
    await p.api.start();
    assert.deepEqual(p.sessions,[]);
    assert.deepEqual(p.changes,[]);
  }
});

test('Untrusted grant data, expired codes, refused or malformed exchanges fail closed', async () => {
  for (const [responses, last] of [
    [[{...grant,code:code+'&other=1'}],'failed'], [[{...grant,poll_interval:0}],'failed'],
    [[grant,404],'expired'], [[grant,403],'failed'], [[grant,{status:'complete'}],'failed']
  ]) {
    const p=make({responses});
    await p.api.start();
    assert.equal(p.phases().at(-1),last);
    assert.deepEqual(p.sessions,[]);
    assert.deepEqual(p.changes,[]);
  }
});

test('Rate limits and transient service errors back off without restarting the grant', async () => {
  const p=make({responses:[grant,429,503,complete]});
  await p.api.start();
  assert.deepEqual(p.sessions,[complete.custom_token]);
  assert.equal(p.requests.length,4);
});

test('Only trusted provider clicks on Cloud login pages replace the popup', () => {
  const p=make();
  const click=(label,trusted=true)=>{
    let handled=false;
    p.handlers.click({ isTrusted:trusted, target:{closest:()=>({textContent:label})},
      preventDefault(){handled=true;}, stopImmediatePropagation(){} });
    return handled;
  };
  assert.equal(click('Log in with Google',false),false);
  assert.equal(click('Use email instead'),false);
  assert.equal(click('LOG IN WITH GOOGLE'),true);
  assert.equal(click('Log in with GitHub'),true);
  p.location.pathname='/workflows';
  assert.equal(click('GitHub'),false);
  p.api.dispose();
});

test('Bundled Firebase client completes sign-in with mock identity endpoints and persists a Cloud session', async () => {
  const p=make({realSdk:true});
  await p.api.start();
  assert.deepEqual(p.changes,[origin+'/']);
  const request=p.requests.find(([url])=>url.includes('accounts:signInWithCustomToken'));
  assert.equal(JSON.parse(request[1].body).token,complete.custom_token);
  assert.equal(JSON.parse(p.data.get('firebase:authUser:fixture-only:[DEFAULT]')).uid,'fixture-user');
  assert.ok(!JSON.stringify(p.events).includes('fixture-refresh'));
});

// A revoked web session after logout cannot be restored from a Firebase record.
// Model the Cloud auth action and its asynchronous web session confirmation.
function afterLogout() {
  const p = make({responses:[grant,complete],realSdk:true});
  const {promise, resolve} = Promise.withResolvers();
  const calls = [];
  const user = { uid:'account-b' };
  const web = {
    start: () => true, isActive: () => true,
    async confirmedInteractiveSignIn(uid) {
      calls.push('confirm');
      return uid === user.uid && await promise;
    },
  };
  p.stores.set('cloudWebSession', web);
  Object.assign(p.auth, {
    isInitialized: true, isAuthenticated: true, currentUser: { uid:'account-a' },
    logout() {
      this.currentUser = null;
      this.isAuthenticated = false;
      calls.push('logout');
    },
    async loginWithCustomToken(token, signal, onPromoting) {
      assert.equal(token,complete.custom_token);
      assert.ok(!signal.aborted);
      calls.push('login');
      onPromoting();
      this.currentUser = user;
      this.isAuthenticated = true;
      return {user};
    }
  });
  p.auth.logout();
  return {...p, calls, web, resolve};
}

test('Account switch after logout waits for the approved Cloud session before navigating', async () => {
  const p=afterLogout();
  let landing;
  p.location.replace = url => {
    p.changes.push(url);
    landing = p.auth.isAuthenticated && p.auth.currentUser?.uid === 'account-b' ? 'studio' : 'login';
  };
  p.resolve(true);
  await p.api.start();
  assert.equal(landing, 'studio');
  assert.deepEqual(p.calls, ['logout','login','confirm']);
  assert.deepEqual(p.changes, [origin+'/']);
  assert.equal(p.requests.length, 2);
  assert.equal(p.data.size, 0);
  assert.ok(!JSON.stringify(p.events).includes(complete.custom_token));
});

test('A refused Cloud session never reloads or retries the approved token with another SDK', async () => {
  const p=afterLogout();
  p.resolve(false);
  await p.api.start();
  assert.deepEqual(p.changes, []);
  assert.equal(p.phases().at(-1), 'failed');
  assert.deepEqual(p.calls, ['logout','login','confirm']);
  assert.equal(p.requests.length, 2);
});

test('An account change or navigation while Cloud confirms the handoff prevents a stale redirect', async () => {
  for (const interrupt of [p=>p.handlers.pagehide(), p=>p.auth.logout(),
    p=>{p.auth.currentUser={uid:'unrelated'};}]) {
    const p=afterLogout();
    p.web.confirmedInteractiveSignIn = async () => { interrupt(p); return true; };
    await p.api.start();
    assert.deepEqual(p.changes, []);
  }
});

test('Cloud confirmation must settle before reload and no identity fields go to the native bridge', async () => {
  const p=afterLogout();
  const entered = Promise.withResolvers();
  const gate = Promise.withResolvers();
  p.web.confirmedInteractiveSignIn = uid => {
    entered.resolve(uid);
    return gate.promise;
  };
  const attempt=p.api.start();
  assert.equal(await entered.promise,'account-b');
  assert.deepEqual(p.changes,[]);
  gate.resolve(true);
  await attempt;
  assert.deepEqual(p.changes,[origin+'/']);
  assert.ok(!JSON.stringify(p.events).includes('account-b'));
});

test('A competing login while signing in cannot be overwritten during token promotion', async () => {
  const p=afterLogout();
  let promoted=false;
  p.auth.loginWithCustomToken=async (_token, _signal, promoting)=>{
    p.auth.currentUser={uid:'other-login'};
    p.auth.isAuthenticated=true;
    promoting();
    promoted=true;
  };
  await p.api.start();
  assert.deepEqual(p.changes,[]);
  assert.equal(promoted,false);
  assert.equal(p.auth.currentUser.uid,'other-login');
  assert.equal(p.phases().at(-1),'failed');
});

test('Unready or unsupported Cloud sessions fail before the browser opens', async () => {
  for (const change of [p=>{p.auth.loading=true;}, p=>{p.auth.isInitialized=false;},
    p=>{delete p.web.confirmedInteractiveSignIn;},p=>{delete p.web.start;},p=>{delete p.auth.loginWithCustomToken;}]) {
    const p=afterLogout();
    change(p);
    p.resolve(true);
    await p.api.start();
    assert.deepEqual(p.requests,[]);
    assert.deepEqual(p.changes,[]);
    assert.equal(p.phases().at(-1),'unavailable');
  }
});
