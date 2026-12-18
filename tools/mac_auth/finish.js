// Copyright Comfy Org. All Rights Reserved.
// Run only inside the embedded Cloud origin, after the user approves in their browser.
import { initializeApp } from '@firebase/app';
import { browserLocalPersistence, initializeAuth, signInWithCustomToken } from '@firebase/auth';

export async function finish(config, token, active) {
  const auth = initializeAuth(initializeApp(config), { persistence: browserLocalPersistence });
  await auth.authStateReady();
  if (!active() || auth.currentUser) throw new Error('The session changed.');
  await signInWithCustomToken(auth, token);
}
