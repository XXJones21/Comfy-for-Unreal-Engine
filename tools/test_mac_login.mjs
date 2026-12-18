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
  vm.runInNewContext('(()=>{\n' + (realSdk ? firebase : '') + '\n;' + login + "('page', " + (realSdk ? 'ComfyFirebase.finish' : 'finish') + ');})()', env);
  return { api:env.__comfyMacLogin, handlers, requests, events, sessions, changes, auth, data, location,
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
