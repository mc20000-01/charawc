"use strict";

const listEl = document.getElementById("list");
const statusEl = document.getElementById("status");
const searchEl = document.getElementById("search");
const proxyToggle = document.getElementById("proxy-toggle");

const openTotpBtn = document.getElementById("open-totp");
const totpPanel = document.getElementById("totp-add");
const totpInput = document.getElementById("totp-input");
const totpSave = document.getElementById("totp-save");
const totpFileBtn = document.getElementById("totp-file-btn");
const totpFile = document.getElementById("totp-file");
const totpCamBtn = document.getElementById("totp-cam-btn");
const totpCamStop = document.getElementById("totp-cam-stop");
const totpCamBox = document.getElementById("totp-cam");
const totpVideo = document.getElementById("totp-video");
const totpCancel = document.getElementById("totp-cancel");
const totpMsgEl = document.getElementById("totp-msg");

let allEntries = [];
let activeTab = null;
let tabHost = "";
let totpButtons = [];
let camStream = null;
let camTimer = 0;

function setStatus(text, isError) {
  statusEl.textContent = text;
  statusEl.className = isError ? "error" : "";
}

function rpc(payload) {
  return new Promise((resolve) => {
    chrome.runtime.sendMessage({ type: "rpc", payload }, (response) => {
      if (chrome.runtime.lastError) {
        resolve({ ok: false, error: { name: "NotAllowedError", message: chrome.runtime.lastError.message } });
      } else {
        resolve(response || { ok: false, error: { name: "NotAllowedError", message: "No response" } });
      }
    });
  });
}

function baseDomain(host) {
  let h = String(host || "").toLowerCase().replace(/\.$/, "");
  if (!h) return "";
  if (h.indexOf(":") >= 0) h = h.split(":")[0];
  if (/^\d+(\.\d+){3}$/.test(h) || h === "localhost") return h;
  const parts = h.split(".");
  if (parts.length <= 2) return h;
  const multi = {
    "co.uk": 1, "org.uk": 1, "ac.uk": 1, "gov.uk": 1, "me.uk": 1,
    "com.au": 1, "net.au": 1, "org.au": 1, "edu.au": 1, "gov.au": 1,
    "co.jp": 1, "ac.jp": 1, "go.jp": 1, "or.jp": 1, "ne.jp": 1,
    "com.br": 1, "com.cn": 1, "com.tw": 1, "com.hk": 1, "co.nz": 1,
    "co.za": 1, "co.in": 1, "co.il": 1, "com.tr": 1, "com.mx": 1,
    "com.ar": 1, "com.sg": 1, "com.my": 1, "co.kr": 1, "or.kr": 1
  };
  const last2 = parts.slice(-2).join(".");
  if (multi[last2] && parts.length >= 3) return parts.slice(-3).join(".");
  return last2;
}

function hostOf(url) {
  const s = String(url || "").trim();
  if (!s) return "";
  const m = s.match(/^([a-z][a-z0-9+.-]*):(\/\/)?/i);
  if (m) {
    const scheme = m[1].toLowerCase();
    const rest = s.slice(m[0].length);
    if (scheme === "http" || scheme === "https") {
      try {
        const u = new URL(s);
        if (u.protocol !== "http:" && u.protocol !== "https:") return "";
        return baseDomain(u.hostname || "");
      } catch (e) { return ""; }
    }
    if (!/^[0-9]/.test(rest)) return "";
  }
  let h = s.toLowerCase().replace(/^\*\./, "");
  h = h.split("/")[0].split("?")[0].split("#")[0].split(":")[0];
  return baseDomain(h);
}

function domainPattern(url) {
  const d = hostOf(url);
  return d ? "*." + d + "/*" : "";
}

function entryHosts(entry) {
  const urls = Array.isArray(entry.urls) ? entry.urls : [];
  const out = [];
  for (const u of urls) {
    const h = hostOf(u);
    if (h) out.push(h);
  }
  return out;
}

function hostMatches(entryHost, host) {
  const a = hostOf(entryHost);
  const b = hostOf(host);
  if (!a || !b) return false;
  return a === b;
}

function entryIsWeb(entry) {
  const urls = Array.isArray(entry.urls) ? entry.urls : [];
  if (urls.length === 0) return true;
  return urls.some((u) => !!hostOf(u));
}

function entryMatchesTab(entry) {
  if (!tabHost) return false;
  return entryHosts(entry).some((h) => hostMatches(h, tabHost));
}

function copyText(text, what) {
  if (!text) {
    setStatus("Nothing to copy for " + what, true);
    return;
  }
  navigator.clipboard.writeText(text).then(() => {
    setStatus("Copied " + what + " to clipboard");
  }).catch(() => {
    setStatus("Could not copy " + what, true);
  });
}

function fillInPage(username, password) {
  const collect = (root, out, depth) => {
    if (!root || depth > 8) return;
    let list;
    try { list = root.querySelectorAll("input"); } catch (e) { return; }
    for (const el of list) out.push(el);
    let all;
    try { all = root.querySelectorAll("*"); } catch (e) { return; }
    for (const el of all) if (el.shadowRoot) collect(el.shadowRoot, out, depth + 1);
  };
  const inputs = [];
  collect(document, inputs, 0);
  const visible = (el) => {
    if (!el || !el.isConnected || el.disabled) return false;
    const type = (el.getAttribute("type") || "").toLowerCase();
    if (type === "hidden") return false;
    const r = el.getBoundingClientRect();
    if (r.width < 2 || r.height < 2) return false;
    const cs = window.getComputedStyle(el);
    return cs.visibility !== "hidden" && cs.display !== "none" && cs.opacity !== "0";
  };
  const vis = inputs.filter(visible);
  const isPw = (el) => (el.getAttribute("type") || "").toLowerCase() === "password";
  const isText = (el) => {
    const type = (el.getAttribute("type") || "text").toLowerCase();
    return type === "text" || type === "email" || type === "tel" || type === "username";
  };
  let pw = vis.find(isPw);
  if (!pw) pw = inputs.find(isPw);
  if (!pw) return false;
  let user = null;
  const scope = pw.form || (pw.closest && pw.closest("form"));
  const scoped = scope ? vis.filter((i) => i.form === scope) : vis;
  const pidx = scoped.indexOf(pw);
  for (let i = pidx >= 0 ? pidx - 1 : scoped.length - 1; i >= 0; i--) {
    if (isText(scoped[i])) { user = scoped[i]; break; }
  }
  if (!user) user = scoped.find(isText) || vis.find(isText);
  const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value").set;
  const set = (el, val) => {
    if (!el) return;
    try { el.focus(); } catch (e) {}
    const desc = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(el), "value") ||
                 Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value");
    if (desc && desc.set) desc.set.call(el, val || ""); else el.value = val || "";
    el.dispatchEvent(new Event("input", { bubbles: true, composed: true }));
    el.dispatchEvent(new Event("change", { bubbles: true, composed: true }));
  };
  set(user, username);
  set(pw, password);
  pw.focus();
  return true;
}

function fillOtpInPage(code) {
  const collect = (root, out, depth) => {
    if (!root || depth > 8) return;
    let list;
    try { list = root.querySelectorAll("input"); } catch (e) { return; }
    for (const el of list) out.push(el);
    let all;
    try { all = root.querySelectorAll("*"); } catch (e) { return; }
    for (const el of all) if (el.shadowRoot) collect(el.shadowRoot, out, depth + 1);
  };
  const inputs = [];
  collect(document, inputs, 0);
  const visible = (el) => {
    if (!el || !el.isConnected || el.disabled) return false;
    const type = (el.getAttribute("type") || "").toLowerCase();
    if (type === "hidden") return false;
    const r = el.getBoundingClientRect();
    if (r.width < 2 || r.height < 2) return false;
    const cs = window.getComputedStyle(el);
    return cs.visibility !== "hidden" && cs.display !== "none" && cs.opacity !== "0";
  };
  const vis = inputs.filter(visible);
  const hint = (el) => [el.name, el.id, el.placeholder, el.getAttribute("aria-label"), el.getAttribute("autocomplete"), typeof el.className === "string" ? el.className : ""].join(" ");
  const re = /(one[- ]?time|otp|totp|2fa|mfa|two[- ]?factor|authenticator|verification code|verify code|security code|auth code|login code|sms code|passcode)/i;
  const isSingleDigit = (el) => {
    const type = (el.getAttribute("type") || "text").toLowerCase();
    if (type === "password" || type === "hidden" || type === "email") return false;
    if (parseInt(el.getAttribute("maxlength") || "0", 10) !== 1) return false;
    const p = el.parentElement;
    const ph = p ? ((p.id || "") + " " + (typeof p.className === "string" ? p.className : "")) : "";
    const anc = el.closest ? el.closest("[class*=otp], [id*=otp], [class*=code], [id*=code], [class*=pin], [id*=pin]") : null;
    return re.test(hint(el)) || /(otp|code|pin|digit|verify|2fa)/i.test(ph) || !!anc;
  };
  const isOtp = (el) => {
    const type = (el.getAttribute("type") || "text").toLowerCase();
    if (type === "password" || type === "email" || type === "hidden" || type === "checkbox" || type === "radio" || type === "submit") return false;
    const ac = (el.getAttribute("autocomplete") || "").toLowerCase();
    const hintText = hint(el);
    const maxlen = parseInt(el.getAttribute("maxlength") || "0", 10);
    const mode = (el.getAttribute("inputmode") || "").toLowerCase();
    const numeric = type === "number" || type === "tel" || mode === "numeric";
    if (ac.includes("one-time-code")) return true;
    if (re.test(hintText)) return true;
    if (numeric && maxlen >= 4 && maxlen <= 10) return true;
    return false;
  };
  const set = (el, val) => {
    try { el.focus(); } catch (e) {}
    const desc = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(el), "value") ||
                 Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value");
    if (desc && desc.set) desc.set.call(el, val || ""); else el.value = val || "";
    el.dispatchEvent(new Event("input", { bubbles: true, composed: true }));
    el.dispatchEvent(new Event("change", { bubbles: true, composed: true }));
  };
  const digits = String(code || "").split("");
  // group of single-digit boxes
  for (const el of vis) {
    if (!isSingleDigit(el)) continue;
    const scope = el.form || (el.closest && el.closest("form")) || el.getRootNode() || document;
    const boxes = vis.filter((i) => isSingleDigit(i) && ((i.form || i.closest("form")) === (el.form || el.closest("form")) || i.parentElement === el.parentElement || scope.contains(i)));
    const group = boxes.length >= 4 && boxes.length <= 8 ? boxes : null;
    if (group) {
      let last = null;
      group.forEach((b, i) => { if (i < digits.length) { set(b, digits[i]); last = b; } });
      if (last) { try { last.focus(); } catch (e) {} }
      return true;
    }
  }
  for (const el of vis) {
    if (isOtp(el)) {
      set(el, String(code || ""));
      try { el.focus(); } catch (e) {}
      return true;
    }
  }
  return false;
}

function makeActionButton(label, primary, onClick) {
  const b = document.createElement("button");
  b.textContent = label;
  if (primary) b.className = "primary";
  b.addEventListener("click", onClick);
  return b;
}

function render() {
  totpButtons = [];
  const query = (searchEl.value || "").trim().toLowerCase();
  const browserEntries = allEntries.filter(entryIsWeb);
  let entries = browserEntries.filter((e) => {
    if (!query) return true;
    const hay = [e.name, e.username, (e.urls || []).join(" "), e.folder].join(" ").toLowerCase();
    return hay.includes(query);
  });
  let note = "";
  if (!query && tabHost) {
    const matching = entries.filter(entryMatchesTab);
    if (matching.length > 0) {
      entries = matching;
    } else if (entries.length > 0) {
      note = "No entries for " + tabHost + "; showing all entries.";
    }
  }
  listEl.textContent = "";
  if (note) setStatus(note);
  if (entries.length === 0) {
    const d = document.createElement("div");
    d.className = "empty";
    d.textContent = browserEntries.length === 0 ? "No entries in the vault." : "No matching entries.";
    listEl.appendChild(d);
    return;
  }
  for (const e of entries) {
    const row = document.createElement("div");
    row.className = "entry";
    const name = document.createElement("div");
    name.className = "name";
    name.textContent = e.name || (e.urls && e.urls[0]) || "Untitled";
    const sub = document.createElement("div");
    sub.className = "sub";
    const parts = [];
    if (e.username) parts.push(e.username);
    if (e.urls && e.urls[0]) parts.push(e.urls[0]);
    sub.textContent = parts.join("  ·  ");
    const actions = document.createElement("div");
    actions.className = "actions";
    actions.appendChild(makeActionButton("Fill", true, () => {
      if (!activeTab || typeof activeTab.id !== "number") {
        setStatus("No active tab to fill", true);
        return;
      }
      chrome.tabs.sendMessage(activeTab.id, { type: "cvFill", username: e.username || "", password: e.password || "", name: e.name || "" }, (res) => {
        if (chrome.runtime.lastError || !res || !res.ok) {
          chrome.scripting.executeScript({
            target: { tabId: activeTab.id, allFrames: true },
            func: fillInPage,
            args: [e.username || "", e.password || ""]
          }).then((results) => {
            const ok = results && results.some((r) => r && r.result);
            if (ok) window.close();
            else setStatus("Could not find a password field on this page", true);
          }).catch((err) => {
            setStatus("Fill failed: " + (err && err.message ? err.message : String(err)), true);
          });
        } else {
          window.close();
        }
      });
    }));
    actions.appendChild(makeActionButton("Copy User", false, () => copyText(e.username, "username")));
    actions.appendChild(makeActionButton("Copy Pass", false, () => copyText(e.password, "password")));
    const parsedTotp = e.totp ? CVTotp.parse(e.totp) : null;
    if (parsedTotp) {
      const tb = makeActionButton("TOTP", false, async () => {
        try { copyText(await CVTotp.code(parsedTotp), "TOTP code"); }
        catch (err) { setStatus("Could not make TOTP code", true); }
      });
      tb.title = "Click to copy the current 6-digit authenticator code";
      totpButtons.push({ btn: tb, parsed: parsedTotp });
      actions.appendChild(tb);
      if (activeTab && typeof activeTab.id === "number") {
        actions.appendChild(makeActionButton("Fill Code", false, async () => {
          let code = "";
          try { code = await CVTotp.code(parsedTotp); } catch (e) {}
          if (!code) { setStatus("Could not make TOTP code", true); return; }
          chrome.tabs.sendMessage(activeTab.id, { type: "cvFillTotp", code: code }, (res) => {
            if (chrome.runtime.lastError || !res || !res.ok) {
              chrome.scripting.executeScript({
                target: { tabId: activeTab.id, allFrames: true },
                func: fillOtpInPage,
                args: [code]
              }).then((results) => {
                const ok = results && results.some((r) => r && r.result);
                if (ok) window.close();
                else setStatus("Could not find an authenticator code box on this page", true);
              }).catch((err) => {
                setStatus("Fill code failed: " + (err && err.message ? err.message : String(err)), true);
              });
            } else {
              window.close();
            }
          });
        }));
      }
    }
    row.appendChild(name);
    row.appendChild(sub);
    row.appendChild(actions);
    listEl.appendChild(row);
  }
  refreshTotpButtons();
}

async function refreshTotpButtons() {
  if (totpButtons.length === 0) return;
  const now = Date.now();
  for (const item of totpButtons) {
    try {
      const code = await CVTotp.code(item.parsed, now);
      const rem = CVTotp.remaining(item.parsed.period, now);
      item.btn.textContent = code + " (" + rem + "s)";
    } catch (e) {
      item.btn.textContent = "TOTP";
    }
  }
}

function totpMsg(text, isError) {
  totpMsgEl.textContent = text || "";
  totpMsgEl.className = isError ? "error" : "";
}

function stopCamera() {
  if (camTimer) { clearInterval(camTimer); camTimer = 0; }
  if (camStream) {
    try { camStream.getTracks().forEach((t) => t.stop()); } catch (e) {}
    camStream = null;
  }
  try { totpVideo.pause(); } catch (e) {}
  totpVideo.srcObject = null;
  totpCamBox.hidden = true;
}

function closeTotpPanel() {
  stopCamera();
  totpPanel.hidden = true;
  totpMsg("", false);
}

async function addTotpFromInput(input) {
  const raw = String(input || "").trim();
  const parsed = CVTotp.parse(raw);
  if (!parsed) {
    totpMsg("Enter an otpauth://totp URI or a base32 secret (at least 8 characters).", true);
    return;
  }
  totpMsg("Saving...", false);
  const res = await rpc({
    cmd: "totp_add",
    uri: raw,
    name: (activeTab && activeTab.title) ? activeTab.title : tabHost,
    url: (activeTab && activeTab.url) ? domainPattern(activeTab.url) : ""
  });
  if (!res || !res.ok) {
    totpMsg((res && res.error && res.error.message) || "Could not add authenticator key", true);
    return;
  }
  const code = await CVTotp.code(parsed);
  const verb = res.action === "updated" ? "Updated" : "Added";
  const name = res.entry_name || "entry";
  totpInput.value = "";
  closeTotpPanel();
  setStatus(verb + " authenticator key for " + name + " (current code " + code + ")");
  await loadEntries();
}

async function startCamera() {
  if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) {
    totpMsg("Camera is not available in this browser.", true);
    return;
  }
  stopCamera();
  totpMsg("Starting camera...", false);
  try {
    camStream = await navigator.mediaDevices.getUserMedia({ video: { facingMode: "environment" }, audio: false });
  } catch (e) {
    totpMsg("Could not open camera: " + (e && e.message ? e.message : String(e)), true);
    return;
  }
  totpVideo.srcObject = camStream;
  try { await totpVideo.play(); } catch (e) {}
  totpCamBox.hidden = false;
  totpMsg("Point the camera at the QR code...", false);
  const canvas = document.createElement("canvas");
  camTimer = setInterval(() => {
    if (!totpVideo.videoWidth || !totpVideo.videoHeight) return;
    const scale = Math.min(1, 640 / Math.max(totpVideo.videoWidth, totpVideo.videoHeight));
    canvas.width = Math.max(1, Math.round(totpVideo.videoWidth * scale));
    canvas.height = Math.max(1, Math.round(totpVideo.videoHeight * scale));
    const ctx = canvas.getContext("2d", { willReadFrequently: true });
    ctx.drawImage(totpVideo, 0, 0, canvas.width, canvas.height);
    const res = CVQr.decodeCanvas(canvas);
    if (!res || !res.data) return;
    stopCamera();
    if (!/^otpauth:\/\/totp\//i.test(res.data)) {
      totpMsg("That QR code is not an authenticator key.", true);
      return;
    }
    totpInput.value = res.data;
    addTotpFromInput(res.data);
  }, 300);
}

async function loadEntries() {
  const status = await rpc({ cmd: "status" });
  if (!status.ok) {
    setStatus((status.error && status.error.message) || "charaVault native host is not reachable. Start charaVault.", true);
    return;
  }
  if (!status.unlocked) {
    setStatus("charaVault is locked. Open charaVault and unlock the vault first.", true);
    return;
  }
  const res = await rpc({ cmd: "entries" });
  if (!res.ok) {
    setStatus((res.error && res.error.message) || "Could not load entries", true);
    return;
  }
  allEntries = Array.isArray(res.entries) ? res.entries : [];
  const visible = allEntries.filter(entryIsWeb);
  if (tabHost) setStatus(visible.length + " entries in vault. Matching " + tabHost + "...");
  else setStatus(visible.length + " entries in vault.");
  render();
}

async function init() {
  chrome.storage.local.get({ proxyEnabled: true }, (res) => {
    proxyToggle.checked = !!res.proxyEnabled;
  });
  const tabs = await chrome.tabs.query({ active: true, currentWindow: true });
  activeTab = tabs && tabs[0] ? tabs[0] : null;
  tabHost = activeTab && activeTab.url ? hostOf(activeTab.url) : "";

  await loadEntries();
}

searchEl.addEventListener("input", render);

setInterval(() => { refreshTotpButtons(); }, 1000);

openTotpBtn.addEventListener("click", () => {
  if (totpPanel.hidden) {
    totpPanel.hidden = false;
    totpMsg("", false);
    totpInput.focus();
  } else {
    closeTotpPanel();
  }
});
totpSave.addEventListener("click", () => addTotpFromInput(totpInput.value));
totpInput.addEventListener("keydown", (ev) => {
  if (ev.key === "Enter") { ev.preventDefault(); addTotpFromInput(totpInput.value); }
});
totpFileBtn.addEventListener("click", () => totpFile.click());
totpFile.addEventListener("change", async () => {
  const f = totpFile.files && totpFile.files[0];
  totpFile.value = "";
  if (!f) return;
  totpMsg("Reading QR image...", false);
  const res = await CVQr.decodeBlob(f);
  if (!res || !res.data) { totpMsg("No QR code found in that image.", true); return; }
  if (!/^otpauth:\/\/totp\//i.test(res.data)) { totpMsg("That QR code is not an authenticator key.", true); return; }
  totpInput.value = res.data;
  await addTotpFromInput(res.data);
});
totpCamBtn.addEventListener("click", startCamera);
totpCamStop.addEventListener("click", () => { stopCamera(); totpMsg("", false); });
totpCancel.addEventListener("click", closeTotpPanel);

proxyToggle.addEventListener("change", () => {
  const enabled = proxyToggle.checked;
  chrome.runtime.sendMessage({ type: "setProxy", enabled }, () => {
    setStatus(enabled ? "Fake security key proxy enabled" : "Fake security key proxy disabled");
  });
});

init().catch((e) => setStatus("Error: " + (e && e.message ? e.message : String(e)), true));
