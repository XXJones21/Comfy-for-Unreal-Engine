// Copyright Comfy Org. All Rights Reserved.
// Only the page holds the verifier and Firebase credentials. Native code opens a fixed
// Cloud URL and accepts events only for the top-level document it injected this into.
(function installMacLogin(pageId, finish, version) {
  'use strict';
  const origin = 'https://cloud.comfy.org';
  if (window !== window.top || location.origin !== origin) return;
  window.__comfyMacLogin?.dispose();
  const send = (event, code = '') => window.ue.comfyunreal.browserlogin(pageId, event, code);
  const encode = bytes => btoa(String.fromCharCode(...bytes))
    .replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/, '');
  const store = name => document.querySelector('#vue-app')?.__vue_app__?.config.globalProperties.$pinia?._s.get(name);
  const eligible = () => {
    const auth = store('auth');
    return location.origin === origin && auth?.isAuthenticated === false &&
      auth.isInitialized !== false && !auth.loading && !auth.currentUser;
  };
  let current;
  let finishing = false;

  async function post(path, data, signal) {
    const timeout = new AbortController();
    const abort = () => timeout.abort();
    signal.addEventListener('abort', abort, { once: true });
    const timer = setTimeout(abort, 10000);
    try {
      const response = await fetch(origin + '/api/auth/desktop-login-codes' + path, {
        method: 'POST', signal: timeout.signal, credentials: 'omit', redirect: 'error',
        cache: 'no-store', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(data)
      });
      if (!response.ok) throw Object.assign(new Error(), { status: response.status });
      return await response.json();
    } finally {
      clearTimeout(timer);
      signal.removeEventListener('abort', abort);
    }
  }

  function cancel() {
    if (!current || finishing) return;
    current.abort();
    current = null;
    send('cancelled');
  }

  async function start() {
    if (current) return;
    if (!eligible()) { send('unavailable'); return; }
    const auth = store('auth');
    const web = store('cloudWebSession');
    if (web && (typeof auth.loginWithCustomToken !== 'function' ||
        typeof web.start !== 'function' || typeof web.isActive !== 'function' ||
        typeof web.confirmedInteractiveSignIn !== 'function')) {
      send('unavailable');
      return;
    }
    const attempt = current = new AbortController();
    const samePage = () => current === attempt && location.origin === origin &&
      auth === store('auth') && web === store('cloudWebSession');
    const active = () => samePage() && eligible();
    send('starting');
    try {
      // Only legacy pages without a Cloud web session need the bundled Firebase client.
      let config;
      if (!web) {
        config = window.__CONFIG__?.firebase_config ?? (await (await fetch(origin + '/api/features', {
          signal: attempt.signal, credentials: 'omit', redirect: 'error', cache: 'no-store'
        })).json()).firebase_config;
        if (!config?.apiKey || !config?.appId || !config?.projectId) throw new Error();
      }
      const verifier = encode(crypto.getRandomValues(new Uint8Array(32)));
      const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(verifier));
      if (!active()) return;
      const grant = await post('', { platform: 'darwin', app_version: 'unreal-' + version,
        code_challenge: encode(new Uint8Array(digest)) }, attempt.signal);
      if (!active()) return;
      const { code, expires_in: ttl, poll_interval: interval } = grant;
      if (!/^dlc_[A-Za-z0-9_-]{43}$/.test(code) || !Number.isInteger(ttl) || ttl < 1 || ttl > 1800 ||
          !Number.isInteger(interval) || interval < 1 || interval > 30) throw new Error();
      const deadline = Date.now() + 1000 * ttl;
      send('open', code);
      let failures = 0;
      while (active()) {
        await new Promise(resolve => setTimeout(resolve, 1000 * Math.max(interval, 2 ** failures)));
        if (!active()) return;
        if (Date.now() >= deadline) { send('expired'); return; }
        let result;
        try {
          result = await post('/exchange', { code, code_verifier: verifier }, attempt.signal);
          failures = 0;
        } catch (e) {
          if (!active()) return;
          if (e.status === 404 || e.status === 410) { send('expired'); return; }
          if ((!e.status || e.status === 429 || e.status >= 500) && ++failures <= 4) continue;
          throw e;
        }
        if (!active()) return;
        if (result.status === 'pending') continue;
        if (result.status !== 'complete' || typeof result.custom_token !== 'string' || !result.custom_token) throw new Error();
        finishing = true;
        send('finishing');
        if (web) {
          // A remembered Firebase login alone cannot reopen a revoked Cloud session.
          // Cloud owns both the interactive sign-in and the new session cookie.
          web.start();
          if (!active() || !web.isActive()) throw new Error();
          const credential = await auth.loginWithCustomToken(result.custom_token, attempt.signal, () => {
            if (!active()) throw new Error();
          });
          const uid = credential?.user?.uid;
          if (!samePage() || !uid || !(await web.confirmedInteractiveSignIn(uid)) ||
              !samePage() || auth.currentUser?.uid !== uid || !auth.isAuthenticated) throw new Error();
        } else {
          await finish(config, result.custom_token, active);
        }
        if (samePage()) location.replace(origin + '/');
        return;
      }
    } catch {
      if (current === attempt) send('failed');
    } finally {
      if (current === attempt) {
        if (!finishing && !active()) send('cancelled');
        current = null;
        finishing = false;
      }
    }
  }

  function socialClick(event) {
    if (!event.isTrusted || !/^\/cloud\/(login|signup)\/?$/.test(location.pathname)) return;
    const button = event.target.closest?.('button');
    if (!button || button.disabled || !/\b(google|github)\b/i.test(button.textContent)) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    void start();
  }
  function dispose() {
    document.removeEventListener('click', socialClick, true);
    window.removeEventListener('pagehide', dispose);
    current?.abort();
    current = null;
  }
  document.addEventListener('click', socialClick, true);
  window.addEventListener('pagehide', dispose);
  window.__comfyMacLogin = { start, cancel, dispose };
  send('ready');
})
