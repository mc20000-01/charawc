/* charaVault extension background service worker */
"use strict";

const NATIVE_HOST = "org.charawc.charavault";
const proxy = chrome.webAuthenticationProxy;

let nativePort = null;
let nextId = 1;
const pending = new Map();

function disconnectAll(message) {
  for (const { resolve } of pending.values()) {
    resolve({ ok: false, error: { name: "NotAllowedError", message } });
  }
  pending.clear();
}

function connectNative() {
  if (nativePort) return nativePort;
  nativePort = chrome.runtime.connectNative(NATIVE_HOST);
  nativePort.onMessage.addListener((msg) => {
    if (msg && typeof msg.id === "number" && pending.has(msg.id)) {
      const entry = pending.get(msg.id);
      pending.delete(msg.id);
      entry.resolve(msg);
    }
  });
  nativePort.onDisconnect.addListener(() => {
    const le = chrome.runtime.lastError;
    const msg = (le && le.message) ? le.message : "charaVault native host disconnected";
    nativePort = null;
    disconnectAll(msg);
  });
  return nativePort;
}

function rpc(payload) {
  return new Promise((resolve) => {
    let port;
    try {
      port = connectNative();
    } catch (e) {
      resolve({ ok: false, error: { name: "NotAllowedError", message: String(e) } });
      return;
    }
    const id = nextId++;
    pending.set(id, { resolve });
    try {
      port.postMessage(Object.assign({ id }, payload));
    } catch (e) {
      pending.delete(id);
      resolve({ ok: false, error: { name: "NotAllowedError", message: String(e) } });
    }
  });
}

async function completeCreate(details, response) {
  try {
    if (response && response.ok && response.responseJson) {
      await proxy.completeCreateRequest({ requestId: details.requestId, responseJson: response.responseJson });
    } else {
      const err = (response && response.error) || { name: "NotAllowedError", message: "charaVault request failed" };
      await proxy.completeCreateRequest({
        requestId: details.requestId,
        error: { name: err.name || "NotAllowedError", message: err.message || "charaVault request failed" }
      });
    }
  } catch (e) {
    console.warn("charaVault completeCreateRequest failed", e);
  }
}

async function completeGet(details, response) {
  try {
    if (response && response.ok && response.responseJson) {
      await proxy.completeGetRequest({ requestId: details.requestId, responseJson: response.responseJson });
    } else {
      const err = (response && response.error) || { name: "NotAllowedError", message: "charaVault request failed" };
      await proxy.completeGetRequest({
        requestId: details.requestId,
        error: { name: err.name || "NotAllowedError", message: err.message || "charaVault request failed" }
      });
    }
  } catch (e) {
    console.warn("charaVault completeGetRequest failed", e);
  }
}

function parseOptions(details) {
  try {
    return JSON.parse(details.requestDetailsJson);
  } catch (e) {
    return null;
  }
}

if (proxy) {
  proxy.onCreateRequest.addListener((details) => {
    const options = parseOptions(details);
    if (!options) {
      completeCreate(details, { ok: false, error: { name: "NotAllowedError", message: "Bad create options JSON" } });
      return;
    }
    rpc({ cmd: "passkey_create", options }).then((res) => completeCreate(details, res));
  });

  proxy.onGetRequest.addListener((details) => {
    const options = parseOptions(details);
    if (!options) {
      completeGet(details, { ok: false, error: { name: "NotAllowedError", message: "Bad get options JSON" } });
      return;
    }
    rpc({ cmd: "passkey_get", options }).then((res) => completeGet(details, res));
  });

  proxy.onIsUvpaaRequest.addListener((details) => {
    rpc({ cmd: "uvpaa" }).then((res) => {
      const isUvpaa = !!(res && res.ok && res.isUvpaa);
      proxy.completeIsUvpaaRequest({ requestId: details.requestId, isUvpaa }).catch((e) => {
        console.warn("charaVault completeIsUvpaaRequest failed", e);
      });
    });
  });
}

async function setProxyEnabled(enabled) {
  if (!proxy) return;
  try {
    if (enabled) await proxy.attach();
    else await proxy.detach();
  } catch (e) {
    /* attach() rejects if already attached, detach() if not attached */
  }
}

function initProxy() {
  chrome.storage.local.get({ proxyEnabled: true }, (res) => {
    if (res.proxyEnabled) setProxyEnabled(true);
  });
}

chrome.runtime.onStartup.addListener(initProxy);
chrome.runtime.onInstalled.addListener(initProxy);
initProxy();

async function fetchImageAsDataUrl(url) {
  try {
    if (!/^https?:/i.test(url)) return { ok: false, error: "Unsupported image URL" };
    const r = await fetch(url, { credentials: "omit", headers: { Accept: "image/*,*/*;q=0.8" } });
    if (!r.ok) return { ok: false, error: "HTTP " + r.status };
    const buf = new Uint8Array(await r.arrayBuffer());
    if (buf.length > 8 * 1024 * 1024) return { ok: false, error: "Image is too large" };
    const ct = r.headers.get("content-type") || "image/png";
    let bin = "";
    const chunk = 0x8000;
    for (let i = 0; i < buf.length; i += chunk) {
      bin += String.fromCharCode.apply(null, buf.subarray(i, i + chunk));
    }
    return { ok: true, dataUrl: "data:" + ct + ";base64," + btoa(bin) };
  } catch (e) {
    return { ok: false, error: String(e) };
  }
}

chrome.runtime.onMessage.addListener((msg, sender, sendResponse) => {
  if (!msg) return false;
  if (msg.type === "rpc") {
    rpc(msg.payload || {}).then(sendResponse);
    return true;
  }
  if (msg.type === "cvFetchImage") {
    fetchImageAsDataUrl(String(msg.url || "")).then(sendResponse);
    return true;
  }
  if (msg.type === "setProxy") {
    const enabled = !!msg.enabled;
    chrome.storage.local.set({ proxyEnabled: enabled }, () => {
      setProxyEnabled(enabled).then(() => sendResponse({ ok: true, enabled }));
    });
    return true;
  }
  return false;
});
