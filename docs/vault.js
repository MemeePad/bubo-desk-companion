"use strict";
const Vault = (() => {
  const te = new TextEncoder(), td = new TextDecoder();
  const CHARS = "abcdefghijkmnpqrstuvwxyz23456789";
  const IDENT = "https://identitytoolkit.googleapis.com/v1/accounts:";

  function toB64(bytes) {
    let s = "";
    for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
    return btoa(s);
  }
  const fromB64 = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
  const random = (n) => crypto.getRandomValues(new Uint8Array(n));
  const randomText = (n) => [...random(n)].map((b) => CHARS[b % 32]).join("");

  function makeCode(l) {
    const json = JSON.stringify({ d: l.db, a: l.api, e: l.email, p: l.pass, k: l.key });
    return "bubo1." + toB64(te.encode(json)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
  }
  function readCode(code) {
    try {
      const m = code.match(/bubo1\.([A-Za-z0-9_-]+)/);
      const j = JSON.parse(td.decode(fromB64(m[1].replace(/-/g, "+").replace(/_/g, "/"))));
      const l = { db: j.d.replace(/\/+$/, ""), api: j.a, email: j.e, pass: j.p, key: j.k };
      if (!l.db.startsWith("https://") || !l.api || !l.email || !l.pass || fromB64(l.key).length !== 32) return null;
      return l;
    } catch { return null; }
  }

  async function account(action, api, email, password) {
    const r = await fetch(`${IDENT}${action}?key=${encodeURIComponent(api)}`, {
      method: "POST", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ email, password, returnSecureToken: true }),
    });
    const j = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(j.error?.message || `login error ${r.status}`);
    return j;
  }

  let last = 0;
  function newId() {
    last = Math.max(last + 1, Date.now());
    return `${String(last).padStart(13, "0")}-${randomText(6)}`;
  }
  const timeOf = (id) => Number(id.slice(0, 13)) / 1000;

  function connect(link) {
    let token = "", until = 0, pendingLogin = null;
    const key = crypto.subtle.importKey("raw", fromB64(link.key), "AES-GCM", false, ["encrypt", "decrypt"]);

    function auth() {
      if (token && Date.now() < until) return Promise.resolve(token);
      pendingLogin ||= account("signInWithPassword", link.api, link.email, link.pass).then((j) => {
        token = j.idToken;
        until = Date.now() + 50 * 60000;
        return token;
      }).finally(() => { pendingLogin = null; });
      return pendingLogin;
    }
    async function url(path, query = "") { return `${link.db}${path}.json?auth=${await auth()}${query}`; }
    async function call(method, path, body, query) {
      for (let attempt = 0; ; attempt++) {
        const r = await fetch(await url(path, query), { method, body });
        if (r.ok) return r;
        token = "";
        if (attempt || (r.status !== 401 && r.status !== 403)) throw new Error(`error ${r.status}`);
      }
    }
    async function seal(label, bytes) {
      const iv = random(12);
      const ct = await crypto.subtle.encrypt({ name: "AES-GCM", iv, additionalData: te.encode(label) }, await key, bytes);
      const out = new Uint8Array(12 + ct.byteLength);
      out.set(iv); out.set(new Uint8Array(ct), 12);
      return toB64(out);
    }
    async function open(label, b64) {
      const raw = fromB64(b64);
      return new Uint8Array(await crypto.subtle.decrypt(
        { name: "AES-GCM", iv: raw.subarray(0, 12), additionalData: te.encode(label) }, await key, raw.subarray(12)));
    }
    return {
      link, url, call,
      forgetToken() { token = ""; },
      async send(msg, wav, after = "") {
        last = Math.max(last, Number(after.slice(0, 13)) || 0);
        const id = newId();
        if (wav) {
          await call("PUT", `/v/${id}`, JSON.stringify(await seal(`voice-in/${id}`, wav)), "&print=silent");
          msg = { ...msg, z: wav.byteLength };
        }
        await call("PUT", `/m/in/${id}`, JSON.stringify(await seal(`in/${id}`, te.encode(JSON.stringify(msg)))), "&print=silent");
        return id;
      },
      async read(dir, id, b64) { return JSON.parse(td.decode(await open(`${dir}/${id}`, b64))); },
      async voice(dir, id) {
        const b64 = await (await call("GET", `/v/${id}`)).json();
        if (!b64) throw new Error("gone");
        return open(`voice-${dir}/${id}`, b64);
      },
      async clean(days) {
        const end = `${String(Date.now() - days * 864e5).padStart(13, "0")}-`;
        for (const dir of ["in", "out"]) {
          const old = await (await call("GET", `/m/${dir}`, undefined,
            `&orderBy=${encodeURIComponent('"$key"')}&limitToFirst=200&endAt=${encodeURIComponent(`"${end}"`)}`)).json();
          const ids = Object.keys(old || {});
          if (!ids.length) continue;
          const none = JSON.stringify(Object.fromEntries(ids.map((i) => [i, null])));
          await call("PATCH", "/v", none, "&print=silent");
          await call("PATCH", `/m/${dir}`, none, "&print=silent");
        }
      },
    };
  }

  async function notifyTopic(link) {
    const buf = new Uint8Array(64);
    buf.set(te.encode("bubo-notify")); buf.set(fromB64(link.key), 32);
    const h = new Uint8Array(await crypto.subtle.digest("SHA-256", buf));
    return "bubo-" + [...h.subarray(0, 12)].map((b) => b.toString(16).padStart(2, "0")).join("");
  }

  return { connect, readCode, makeCode, notifyTopic, account, random, randomText, toB64, timeOf };
})();
