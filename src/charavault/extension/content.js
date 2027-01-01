/* charaVault in-page helper: finds username/password boxes, shows a fill
 * popup near them, and offers a save/update popup when a login is submitted. */
(() => {
  "use strict";
  if (window.__charavaultContentLoaded) return;
  window.__charavaultContentLoaded = true;

  const HOST_ID = "charavault-extension-root";

  function rpc(payload) {
    return new Promise((resolve) => {
      try {
        chrome.runtime.sendMessage({ type: "rpc", payload }, (res) => {
          if (chrome.runtime.lastError) {
            resolve({ ok: false, error: { message: chrome.runtime.lastError.message } });
          } else {
            resolve(res || { ok: false, error: { message: "No response" } });
          }
        });
      } catch (e) {
        resolve({ ok: false, error: { message: String(e) } });
      }
    });
  }

  let host = document.getElementById(HOST_ID);
  if (host) return;
  host = document.createElement("div");
  host.id = HOST_ID;
  host.style.cssText = "all: initial; position: fixed; inset: 0; width: 0; height: 0; z-index: 2147483647; pointer-events: none;";
  (document.documentElement || document.body).appendChild(host);
  const shadow = host.attachShadow({ mode: "open" });
  shadow.innerHTML = `
<style>
  * { box-sizing: border-box; font-family: system-ui, -apple-system, "Segoe UI", sans-serif; }
  .cv-fab { position: fixed; width: 28px; height: 28px; border-radius: 6px; border: 1px solid #0d47a1; background: #175ddc; color: #fff; font: 700 10px system-ui, sans-serif; cursor: pointer; box-shadow: 0 2px 8px rgba(0,0,0,.35); display: none; pointer-events: auto; align-items: center; justify-content: center; padding: 0; z-index: 2147483647; }
  .cv-fab:hover { background: #1249b3; }
  .cv-panel { position: fixed; width: 312px; max-height: 390px; display: none; flex-direction: column; background: #fff; color: #1f2328; border: 1px solid #c9d0d8; border-radius: 9px; box-shadow: 0 8px 30px rgba(0,0,0,.35); overflow: hidden; pointer-events: auto; z-index: 2147483647; font-size: 13px; }
  .cv-head { background: #175ddc; color: #fff; padding: 8px 10px; display: flex; align-items: center; gap: 8px; font-weight: 600; }
  .cv-head span { flex: 1; }
  .cv-x { background: none; border: none; color: #fff; font-size: 18px; cursor: pointer; padding: 0 2px; line-height: 1; }
  .cv-search-wrap { padding: 7px 9px; border-bottom: 1px solid #e6eaef; background: #fff; }
  .cv-search { width: 100%; padding: 6px 8px; border: 1px solid #c9d0d8; border-radius: 5px; font-size: 13px; outline: none; color: #1f2328; background: #fff; }
  .cv-search:focus { border-color: #175ddc; }
  .cv-list { overflow-y: auto; background: #fff; }
  .cv-item { padding: 7px 10px; border-bottom: 1px solid #eef1f4; cursor: pointer; }
  .cv-item:hover { background: #f0f5ff; }
  .cv-name { font-weight: 600; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .cv-sub { font-size: 11.5px; color: #5a636e; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; margin-top: 1px; }
  .cv-empty { padding: 14px 10px; color: #5a636e; font-size: 12px; text-align: center; line-height: 1.4; }
  .cv-foot { padding: 5px 9px; font-size: 11px; color: #7a8490; background: #f6f8fb; border-top: 1px solid #e6eaef; display: none; }
  .cv-save { position: fixed; right: 16px; bottom: 16px; width: 306px; background: #fff; color: #1f2328; border: 1px solid #c9d0d8; border-radius: 10px; box-shadow: 0 8px 30px rgba(0,0,0,.4); padding: 11px 12px; display: none; pointer-events: auto; z-index: 2147483647; font-size: 13px; }
  .cv-save-title { font-weight: 700; margin-bottom: 3px; color: #175ddc; }
  .cv-save-msg { color: #434b55; font-size: 12px; line-height: 1.35; word-break: break-word; margin-bottom: 9px; }
  .cv-save-actions { display: flex; justify-content: flex-end; gap: 6px; }
  .cv-btn { border: 1px solid #c9d0d8; background: #fff; color: #1f2328; border-radius: 5px; padding: 5px 9px; font-size: 12px; cursor: pointer; }
  .cv-btn:hover { background: #eef3fb; border-color: #175ddc; }
  .cv-btn.primary { background: #175ddc; border-color: #175ddc; color: #fff; }
  .cv-btn.primary:hover { background: #1249b3; }
  .cv-toast { position: fixed; left: 50%; bottom: 24px; transform: translateX(-50%); background: #1f2328; color: #fff; padding: 8px 12px; border-radius: 7px; font-size: 12px; display: none; pointer-events: none; z-index: 2147483647; max-width: 80vw; box-shadow: 0 4px 16px rgba(0,0,0,.35); }
  .cv-qr-fab { position: fixed; width: auto; height: 26px; padding: 0 8px; border-radius: 6px; border: 1px solid #0b5c2e; background: #0f7b3f; color: #fff; font: 600 11px system-ui, sans-serif; cursor: pointer; box-shadow: 0 2px 8px rgba(0,0,0,.35); display: none; pointer-events: auto; z-index: 2147483647; white-space: nowrap; }
  .cv-qr-fab:hover { background: #0b5c2e; }
  .cv-qr-fab:disabled { opacity: .6; cursor: default; }
  .cv-otp-fab { position: fixed; width: auto; height: 26px; padding: 0 8px; border-radius: 6px; border: 1px solid #542c85; background: #6f42c1; color: #fff; font: 600 11px system-ui, sans-serif; cursor: pointer; box-shadow: 0 2px 8px rgba(0,0,0,.35); display: none; pointer-events: auto; z-index: 2147483647; white-space: nowrap; }
  .cv-otp-fab:hover { background: #542c85; }
  .cv-otp-fab:disabled { opacity: .6; cursor: default; }
</style>
<button class="cv-fab" title="Fill with charaVault">CV</button>
<button class="cv-qr-fab" title="Add this authenticator key to charaVault">+ Auth key</button>
<button class="cv-otp-fab" title="Fill the 6-digit authenticator code from charaVault">CV code</button>
<div class="cv-panel" role="dialog" aria-label="charaVault fill">
  <div class="cv-head"><span>charaVault</span><button class="cv-x" title="Close">×</button></div>
  <div class="cv-search-wrap"><input class="cv-search" type="search" placeholder="Search entries..." autocomplete="off"></div>
  <div class="cv-list"></div>
  <div class="cv-foot"></div>
</div>
<div class="cv-save" role="dialog" aria-label="charaVault save login">
  <div class="cv-save-title">charaVault</div>
  <div class="cv-save-msg"></div>
  <div class="cv-save-actions"><button class="cv-btn cv-save-dismiss">Not now</button><button class="cv-btn primary cv-save-go">Save</button></div>
</div>
<div class="cv-toast"></div>`;

  const fab = shadow.querySelector(".cv-fab");
  const qrFab = shadow.querySelector(".cv-qr-fab");
  const otpFab = shadow.querySelector(".cv-otp-fab");
  const panel = shadow.querySelector(".cv-panel");
  const panelClose = shadow.querySelector(".cv-x");
  const search = shadow.querySelector(".cv-search");
  const listEl = shadow.querySelector(".cv-list");
  const foot = shadow.querySelector(".cv-foot");
  const saveBox = shadow.querySelector(".cv-save");
  const saveMsg = shadow.querySelector(".cv-save-msg");
  const saveGo = shadow.querySelector(".cv-save-go");
  const saveDismiss = shadow.querySelector(".cv-save-dismiss");
  const toastEl = shadow.querySelector(".cv-toast");

  let activeField = null;
  let activePassword = null;
  let activeUsername = null;
  let entries = [];
  let filteredEntries = [];
  let lastPromptKey = "";
  let promptData = null;
  let toastTimer = 0;
  let qrCandidate = null;
  let qrDismissKey = "";
  let qrScanTimer = 0;
  let otpTarget = null;

  function toast(text) {
    toastEl.textContent = text;
    toastEl.style.display = "block";
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => { toastEl.style.display = "none"; }, 2800);
  }

  function isTextField(el) {
    if (!el || el.tagName !== "INPUT") return false;
    const type = (el.getAttribute("type") || "text").toLowerCase();
    return type === "text" || type === "email" || type === "tel" || type === "username";
  }

  function isPasswordInput(el) {
    return !!(el && el.tagName === "INPUT" && (el.getAttribute("type") || "").toLowerCase() === "password");
  }

  function isVisible(el) {
    if (!el || !el.isConnected || el.disabled) return false;
    const type = (el.getAttribute("type") || "").toLowerCase();
    if (type === "hidden") return false;
    const r = el.getBoundingClientRect();
    if (r.width < 2 || r.height < 2) return false;
    const cs = window.getComputedStyle(el);
    if (cs.visibility === "hidden" || cs.display === "none" || cs.opacity === "0") return false;
    return true;
  }

  function collectInputs(root, out, depth) {
    if (!root || depth > 8) return;
    let list;
    try { list = root.querySelectorAll("input"); } catch (e) { return; }
    for (const el of list) out.push(el);
    let all;
    try { all = root.querySelectorAll("*"); } catch (e) { return; }
    for (const el of all) {
      if (el.shadowRoot) collectInputs(el.shadowRoot, out, depth + 1);
    }
  }

  function visibleInputsIn(scope) {
    const out = [];
    collectInputs(scope === document ? document : scope, out, 0);
    return out.filter(isVisible);
  }

  function findPasswordForField(field) {
    if (!field) return null;
    if (isPasswordInput(field)) return field;
    const scope = (field.form) || (field.closest && field.closest("form")) || field.getRootNode() || document;
    let inputs = visibleInputsIn(scope);
    if (field.form) {
      const inForm = inputs.filter((i) => i.form === field.form);
      if (inForm.some(isPasswordInput)) inputs = inForm;
    }
    const idx = inputs.indexOf(field);
    for (let i = idx >= 0 ? idx + 1 : 0; i < inputs.length; i++) {
      if (isPasswordInput(inputs[i])) return inputs[i];
    }
    for (const i of inputs) if (isPasswordInput(i)) return i;
    return null;
  }

  function usernameInputFor(pw) {
    if (!pw) return null;
    const scope = (pw.form) || (pw.closest && pw.closest("form")) || pw.getRootNode() || document;
    let inputs = visibleInputsIn(scope);
    if (pw.form) {
      const inForm = inputs.filter((i) => i.form === pw.form);
      if (inForm.some(isTextField)) inputs = inForm;
    }
    const pidx = inputs.indexOf(pw);
    for (let i = pidx >= 0 ? pidx - 1 : inputs.length - 1; i >= 0; i--) {
      if (isTextField(inputs[i])) return inputs[i];
    }
    for (const i of inputs) {
      if (isTextField(i)) return i;
    }
    return null;
  }

  function firstVisiblePassword() {
    const inputs = visibleInputsIn(document);
    return inputs.find(isPasswordInput) || null;
  }

  function currentHost() {
    return (location.hostname || "").toLowerCase();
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
    const out = [];
    const urls = Array.isArray(entry.urls) ? entry.urls : [];
    for (const u of urls) {
      const h = hostOf(u);
      if (h) out.push(h);
    }
    return out;
  }

  function entryIsWeb(entry) {
    const urls = Array.isArray(entry.urls) ? entry.urls : [];
    if (urls.length === 0) return true;
    return urls.some((u) => !!hostOf(u));
  }

  function hostMatches(entryHost, host) {
    const a = hostOf(entryHost);
    const b = hostOf(host);
    if (!a || !b) return false;
    return a === b;
  }

  function setActiveField(field) {
    if (!field || host.contains(field)) return;
    if (!isPasswordInput(field) && !isTextField(field)) return;
    if (!isVisible(field)) return;
    if (isPasswordInput(field)) {
      activePassword = field;
      activeField = field;
      activeUsername = usernameInputFor(field);
    } else {
      const pw = findPasswordForField(field);
      if (!pw) return;
      activeField = field;
      activeUsername = field;
      activePassword = pw;
    }
    placeFab();
  }

  function placeFab() {
    const target = (activePassword && isVisible(activePassword)) ? activePassword : activeField;
    if (!target || !isVisible(target)) { fab.style.display = "none"; return; }
    const r = target.getBoundingClientRect();
    let left = r.right + 6;
    let top = r.top + Math.max(0, (r.height - 28) / 2);
    if (left + 34 > window.innerWidth) left = Math.max(4, r.right - 34);
    if (top < 4) top = 4;
    if (top + 32 > window.innerHeight) top = Math.max(4, window.innerHeight - 36);
    fab.style.left = left + "px";
    fab.style.top = top + "px";
    fab.style.display = "flex";
  }

  function placePanel() {
    const target = (activePassword && isVisible(activePassword)) ? activePassword : activeField;
    if (!target) return;
    const r = target.getBoundingClientRect();
    let left = Math.min(Math.max(6, r.left), Math.max(6, window.innerWidth - 318));
    let top = r.bottom + 6;
    if (top + 392 > window.innerHeight) top = Math.max(6, r.top - 396);
    panel.style.left = left + "px";
    panel.style.top = top + "px";
  }

  function renderPanelMessage(text) {
    listEl.textContent = "";
    const d = document.createElement("div");
    d.className = "cv-empty";
    d.textContent = text;
    listEl.appendChild(d);
    foot.style.display = "none";
  }

  function renderPanel() {
    const q = (search.value || "").trim().toLowerCase();
    const siteHost = currentHost();
    let list = entries.filter(entryIsWeb);
    if (q) {
      list = list.filter((e) => {
        const hay = [e.name, e.username, (e.urls || []).join(" "), e.folder].join(" ").toLowerCase();
        return hay.includes(q);
      });
    } else if (siteHost) {
      const matching = list.filter((e) => entryHosts(e).some((h) => hostMatches(h, siteHost)));
      if (matching.length) list = matching;
    }
    list.sort((a, b) => {
      const am = entryHosts(a).some((h) => hostMatches(h, siteHost)) ? 0 : 1;
      const bm = entryHosts(b).some((h) => hostMatches(h, siteHost)) ? 0 : 1;
      if (am !== bm) return am - bm;
      return (a.name || "").localeCompare(b.name || "");
    });
    filteredEntries = list;
    listEl.textContent = "";
    if (list.length === 0) {
      renderPanelMessage(entries.length === 0 ? "No entries in the vault." : "No matching entries.");
      return;
    }
    const max = 150;
    for (const e of list.slice(0, max)) {
      const row = document.createElement("div");
      row.className = "cv-item";
      const name = document.createElement("div");
      name.className = "cv-name";
      name.textContent = e.name || (e.urls && e.urls[0]) || "Untitled";
      const sub = document.createElement("div");
      sub.className = "cv-sub";
      const bits = [];
      if (e.username) bits.push(e.username);
      if (e.urls && e.urls[0]) bits.push(e.urls[0]);
      sub.textContent = bits.join("  ·  ");
      row.appendChild(name);
      row.appendChild(sub);
      row.addEventListener("mousedown", (ev) => ev.preventDefault());
      row.addEventListener("click", () => fillEntry(e));
      listEl.appendChild(row);
    }
    foot.style.display = "block";
    foot.textContent = (list.length > max ? "Showing " + max + " of " + list.length + " entries" : "Click an entry to fill this login");
  }

  function openPanel() {
    if (!activePassword || !isVisible(activePassword)) {
      activePassword = activeField ? findPasswordForField(activeField) : null;
    }
    if (!activePassword) { toast("No password box found on this page"); return; }
    placePanel();
    panel.style.display = "flex";
    search.value = "";
    renderPanelMessage("Loading entries...");
    rpc({ cmd: "status" }).then((st) => {
      if (!st.ok) { renderPanelMessage("charaVault app is not reachable. Start charaVault."); return; }
      if (!st.unlocked) { renderPanelMessage("charaVault is locked. Open charaVault and unlock it first."); return; }
      return rpc({ cmd: "entries" }).then((res) => {
        if (!res.ok) {
          renderPanelMessage((res.error && res.error.message) || "Could not load entries.");
          return;
        }
        entries = Array.isArray(res.entries) ? res.entries : [];
        renderPanel();
      });
    });
  }

  function hidePanel() {
    panel.style.display = "none";
  }

  function setInputValue(el, value) {
    if (!el) return;
    try { el.focus(); } catch (e) {}
    const proto = Object.getPrototypeOf(el);
    const desc = Object.getOwnPropertyDescriptor(proto, "value") ||
                 Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value");
    if (desc && desc.set) desc.set.call(el, value || "");
    else el.value = value || "";
    el.dispatchEvent(new Event("input", { bubbles: true, composed: true }));
    el.dispatchEvent(new Event("change", { bubbles: true, composed: true }));
  }

  function fillEntry(entry) {
    let pw = (activePassword && isVisible(activePassword)) ? activePassword : null;
    if (!pw) pw = firstVisiblePassword();
    if (!pw) { toast("No password box found on this page"); return; }
    let user = (activeUsername && isVisible(activeUsername)) ? activeUsername : usernameInputFor(pw);
    setInputValue(user, entry.username || "");
    setInputValue(pw, entry.password || "");
    hidePanel();
    fab.style.display = "none";
    toast("Filled " + (entry.name || entry.username || "entry"));
  }

  function extractCredentials(scope) {
    const inputs = visibleInputsIn(scope || document);
    let pw = inputs.find((i) => isPasswordInput(i) && i.value);
    if (!pw) return null;
    const user = usernameInputFor(pw);
    return {
      username: user ? (user.value || "").trim() : "",
      password: pw.value || "",
      scope: pw.form || (pw.closest && pw.closest("form")) || document
    };
  }

  function hideSavePrompt() {
    saveBox.style.display = "none";
    promptData = null;
  }

  function showSavePrompt(cred, url, mode, entryName) {
    promptData = {
      cred: { username: cred.username, password: cred.password },
      url,
      mode,
      name: (document.title && document.title.trim()) ? document.title.trim() : currentHost()
    };
    const who = cred.username ? cred.username : "(no username)";
    if (mode === "update") {
      saveMsg.textContent = "Update the saved password for " + who + " on " + currentHost() + "?";
      saveGo.textContent = "Update";
    } else {
      saveMsg.textContent = "Save new login for " + who + " on " + currentHost() + "?";
      saveGo.textContent = "Save";
    }
    void entryName;
    saveBox.style.display = "block";
  }

  function maybeShowSavePrompt(cred, url) {
    if (!cred || !cred.password) return;
    if (!/^https?:/i.test(url)) return;
    const siteHost = currentHost();
    const pattern = domainPattern(url);
    if (!pattern) return;
    const key = siteHost + "|" + cred.username + "|" + cred.password.length;
    if (key === lastPromptKey) return;
    lastPromptKey = key;
    rpc({ cmd: "status" }).then((st) => {
      if (!st.ok) { toast("charaVault app is not reachable."); return; }
      if (!st.unlocked) { toast("charaVault is locked. Unlock it to save this login."); return; }
      return rpc({ cmd: "entries" }).then((res) => {
        if (!res.ok) return;
        const list = Array.isArray(res.entries) ? res.entries : [];
        const match = list.find((e) =>
          (e.username || "") === (cred.username || "") &&
          entryHosts(e).some((h) => hostMatches(h, siteHost)));
        if (match && match.password === cred.password) return;
        showSavePrompt(cred, pattern, match ? "update" : "add", match ? match.name : "");
      });
    });
  }

  function isLoginButton(el) {
    if (!el || !el.tagName) return false;
    const tag = el.tagName.toLowerCase();
    const type = (el.getAttribute("type") || "").toLowerCase();
    if (tag === "button" || (tag === "input" && (type === "submit" || type === "button" || type === "image"))) {
      if (type === "submit" || type === "image") return true;
      const text = ((el.innerText || el.value || el.getAttribute("aria-label") || el.getAttribute("title") || "") + "").trim().toLowerCase();
      return /(log\s*in|sign\s*in|signin|login|continue|next|submit|enter|log on)/.test(text);
    }
    return false;
  }

  function inOurUi(ev) {
    try { return ev.composedPath && ev.composedPath().includes(host); } catch (e) { return false; }
  }

  document.addEventListener("focusin", (ev) => {
    if (inOurUi(ev)) return;
    const path = ev.composedPath ? ev.composedPath() : [ev.target];
    const field = path.find((el) => el && el.tagName === "INPUT") || ev.target;
    if (field && field.tagName === "INPUT") {
      setOtpTarget(field);
      const otp = otpTarget;
      setActiveField(field);
      if (otp) maybeAutoFillOtp(otp);
    }
  }, true);

  document.addEventListener("click", (ev) => {
    if (inOurUi(ev)) return;
    const path = ev.composedPath ? ev.composedPath() : [ev.target];
    const field = path.find((el) => el && el.tagName === "INPUT");
    if (field) {
      setOtpTarget(field);
      setActiveField(field);
    }
  }, true);

  document.addEventListener("mousedown", (ev) => {
    if (inOurUi(ev)) return;
    fab.style.display = "none";
    hidePanel();
  }, true);

  document.addEventListener("submit", (ev) => {
    if (inOurUi(ev)) return;
    const path = ev.composedPath ? ev.composedPath() : [ev.target];
    const form = path.find((el) => el && el.tagName === "FORM") || (ev.target && ev.target.closest && ev.target.closest("form"));
    const cred = extractCredentials(form || document);
    if (cred) maybeShowSavePrompt(cred, location.href);
  }, true);

  document.addEventListener("click", (ev) => {
    if (inOurUi(ev)) return;
    const path = ev.composedPath ? ev.composedPath() : [ev.target];
    const t = path[0];
    if (!isLoginButton(t)) return;
    const form = t.form || (t.closest && t.closest("form")) || (activePassword && (activePassword.form || activePassword.closest("form"))) || document;
    const cred = extractCredentials(form);
    if (!cred) return;
    setTimeout(() => maybeShowSavePrompt(cred, location.href), 350);
  }, true);

  /* ---- 6-digit authenticator code autofill ---- */

  const OTP_HINT_RE = /(one[- ]?time|otp|totp|2fa|mfa|two[- ]?factor|authenticator|verification code|verify code|security code|auth code|login code|sms code|passcode)/i;

  function inputHint(el) {
    return [el.name, el.id, el.placeholder, el.getAttribute("aria-label"), el.getAttribute("autocomplete"), el.getAttribute("data-testid"), typeof el.className === "string" ? el.className : ""].join(" ");
  }

  function isOtpSingle(el) {
    if (!el || el.tagName !== "INPUT" || !isVisible(el)) return false;
    const type = (el.getAttribute("type") || "text").toLowerCase();
    if (type === "password" || type === "email" || type === "hidden" || type === "checkbox" || type === "radio" || type === "submit" || type === "button") return false;
    const ac = (el.getAttribute("autocomplete") || "").toLowerCase();
    const hint = inputHint(el);
    const maxlen = parseInt(el.getAttribute("maxlength") || "0", 10);
    const mode = (el.getAttribute("inputmode") || "").toLowerCase();
    const numeric = type === "number" || type === "tel" || mode === "numeric";
    if (ac.includes("one-time-code")) return true;
    if (OTP_HINT_RE.test(hint)) return true;
    if (numeric && maxlen >= 4 && maxlen <= 10) return true;
    if (numeric && /\bcode\b/i.test(hint)) return true;
    return false;
  }

  function isSingleDigitBox(el) {
    if (!el || el.tagName !== "INPUT" || !isVisible(el)) return false;
    const type = (el.getAttribute("type") || "text").toLowerCase();
    if (type === "password" || type === "hidden" || type === "email" || type === "checkbox" || type === "radio") return false;
    const maxlen = parseInt(el.getAttribute("maxlength") || "0", 10);
    if (maxlen !== 1) return false;
    const hint = inputHint(el);
    const p = el.parentElement;
    const phint = p ? ((p.id || "") + " " + (typeof p.className === "string" ? p.className : "")) : "";
    const ancestor = el.closest ? el.closest("[class*=otp], [id*=otp], [class*=code], [id*=code], [class*=pin], [id*=pin]") : null;
    return OTP_HINT_RE.test(hint) || /(otp|code|pin|digit|verify|2fa)/i.test(phint) || !!ancestor;
  }

  function otpScopeFor(el) {
    return (el.form) || (el.closest && el.closest("form")) || el.getRootNode() || document;
  }

  function buildOtpTarget(el) {
    if (!el || el.tagName !== "INPUT" || host.contains(el)) return null;
    if (isSingleDigitBox(el)) {
      const scope = otpScopeFor(el);
      const boxes = visibleInputsIn(scope).filter(isSingleDigitBox);
      if (boxes.length >= 4 && boxes.length <= 8) return { kind: "group", inputs: boxes, anchor: el };
    }
    if (isOtpSingle(el)) return { kind: "single", input: el, anchor: el };
    return null;
  }

  function findVisibleOtpTarget() {
    const inputs = visibleInputsIn(document);
    for (const el of inputs) {
      if (isSingleDigitBox(el)) {
        const scope = otpScopeFor(el);
        const boxes = visibleInputsIn(scope).filter(isSingleDigitBox);
        if (boxes.length >= 4 && boxes.length <= 8) return { kind: "group", inputs: boxes, anchor: el };
      }
    }
    for (const el of inputs) {
      if (isOtpSingle(el)) return { kind: "single", input: el, anchor: el };
    }
    return null;
  }

  function targetAnchor(t) {
    if (!t) return null;
    if (t.kind === "group") return t.inputs[0] || null;
    return t.input || null;
  }

  function placeOtpFab() {
    const anchor = targetAnchor(otpTarget);
    if (!anchor || !isVisible(anchor)) { otpFab.style.display = "none"; return; }
    const r = anchor.getBoundingClientRect();
    if (!inViewport(r)) { otpFab.style.display = "none"; return; }
    let left = r.right + 6;
    if (otpTarget.kind === "group") {
      const last = otpTarget.inputs[otpTarget.inputs.length - 1];
      const lr = last && isVisible(last) ? last.getBoundingClientRect() : r;
      left = lr.right + 6;
    }
    let top = r.top + Math.max(0, (r.height - 26) / 2);
    if (left + 80 > window.innerWidth) left = Math.max(4, r.left - 80);
    if (top < 4) top = 4;
    if (top + 30 > window.innerHeight) top = Math.max(4, window.innerHeight - 32);
    otpFab.style.left = left + "px";
    otpFab.style.top = top + "px";
    otpFab.style.display = "block";
  }

  function refreshOtpTarget() {
    if (otpTarget) {
      const ok = otpTarget.kind === "group"
        ? otpTarget.inputs.every((b) => isVisible(b))
        : isVisible(otpTarget.input);
      if (!ok) otpTarget = null;
    }
    if (!otpTarget) otpTarget = findVisibleOtpTarget();
    if (otpTarget) placeOtpFab(); else otpFab.style.display = "none";
  }

  function setOtpTarget(el) {
    const t = buildOtpTarget(el);
    if (!t) {
      // keep an existing group if the focused box is one of its members
      if (otpTarget && otpTarget.kind === "group" && el && otpTarget.inputs.indexOf(el) >= 0) {
        placeOtpFab();
        return;
      }
      otpTarget = null;
      refreshOtpTarget();
      return;
    }
    otpTarget = t;
    placeOtpFab();
  }

  async function entryTotpMatches() {
    const status = await rpc({ cmd: "status" });
    if (!status.ok) return { error: "charaVault app is not reachable." };
    if (!status.unlocked) return { error: "charaVault is locked. Open charaVault and unlock it first." };
    const res = await rpc({ cmd: "entries" });
    if (!res.ok) return { error: (res.error && res.error.message) || "Could not load entries." };
    const list = (Array.isArray(res.entries) ? res.entries : [])
      .map((e) => ({ e: e, parsed: e.totp ? CVTotp.parse(e.totp) : null }))
      .filter((x) => x.parsed);
    if (list.length === 0) return { error: "No authenticator keys in the vault." };
    const siteHost = currentHost();
    let matches = list.filter((x) => entryHosts(x.e).some((h) => hostMatches(h, siteHost)));
    if (matches.length === 0) return { error: "No authenticator key saved for " + (siteHost || "this page") + "." };
    if (matches.length > 1) {
      const anchor = targetAnchor(otpTarget);
      const userEl = usernameInputFor(anchor);
      const uval = userEl && userEl.value ? userEl.value.trim().toLowerCase() : "";
      if (uval) {
        const byUser = matches.filter((x) => (x.e.username || "").toLowerCase() === uval);
        if (byUser.length) matches = byUser;
      }
    }
    return { matches: matches };
  }

  async function fillOtpCode(target, code) {
    if (!target || !code) return false;
    if (target.kind === "group") {
      const digits = String(code).split("");
      let last = null;
      target.inputs.forEach((box, i) => {
        if (i < digits.length) { setInputValue(box, digits[i]); last = box; }
      });
      if (last) { try { last.focus(); } catch (e) {} }
      return true;
    }
    if (target.kind === "single") {
      setInputValue(target.input, String(code));
      try { target.input.focus(); } catch (e) {}
      return true;
    }
    return false;
  }

  async function fillOtpFromVault(opts) {
    const t = otpTarget || findVisibleOtpTarget();
    if (!t) return { ok: false, error: "No authenticator code box found on this page." };
    const auto = !!(opts && opts.auto);
    if (auto) {
      if (t.kind === "single" && t.input.value) return { ok: false, skipped: true };
      if (t.kind === "group" && t.inputs.some((b) => b.value)) return { ok: false, skipped: true };
    }
    const found = await entryTotpMatches();
    if (found.error) return { ok: false, error: found.error };
    if (auto && found.matches.length !== 1) return { ok: false, skipped: true };
    const pick = found.matches[0];
    let code = null;
    try { code = await CVTotp.code(pick.parsed); } catch (e) { code = null; }
    if (!code) return { ok: false, error: "Could not make an authenticator code." };
    const filled = await fillOtpCode(t, code);
    if (!filled) return { ok: false, error: "Could not fill the authenticator code." };
    const msg = "Filled code " + code + " for " + (pick.e.name || currentHost());
    return { ok: true, code: code, message: msg };
  }

  async function onOtpFabClick() {
    if (!otpTarget) { toast("No authenticator code box found"); return; }
    otpFab.disabled = true;
    try {
      const res = await fillOtpFromVault();
      if (res && res.ok) toast(res.message);
      else toast((res && res.error) || "Could not fill authenticator code");
    } finally {
      otpFab.disabled = false;
    }
  }

  async function maybeAutoFillOtp(target) {
    if (!target) return;
    const res = await fillOtpFromVault({ auto: true });
    if (res && res.ok) toast(res.message);
    else if (res && res.error && !res.skipped) {
      if (/No authenticator key saved/.test(res.error)) return;
      if (/charaVault is locked/.test(res.error)) return;
    }
  }

  otpFab.addEventListener("mousedown", (ev) => ev.preventDefault());
  otpFab.addEventListener("click", (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    onOtpFabClick();
  });

  function reposition() {
    if (fab.style.display !== "none") placeFab();
    if (panel.style.display !== "none") placePanel();
    if (qrFab.style.display !== "none") placeQrFab();
    if (otpFab.style.display !== "none") placeOtpFab();
  }
  window.addEventListener("scroll", reposition, true);
  window.addEventListener("resize", reposition, true);

  /* ---- authenticator key (TOTP) detection and QR add ---- */

  function bgFetchImage(url) {
    return new Promise((resolve) => {
      try {
        chrome.runtime.sendMessage({ type: "cvFetchImage", url }, (res) => {
          if (chrome.runtime.lastError) resolve({ ok: false, error: chrome.runtime.lastError.message });
          else resolve(res || { ok: false, error: "No response" });
        });
      } catch (e) { resolve({ ok: false, error: String(e) }); }
    });
  }

  function isTotpUri(s) {
    return typeof s === "string" && /^otpauth:\/\/totp\//i.test(s.trim());
  }

  function cleanUriMatch(s) {
    return String(s || "").replace(/[.,;:)\]]+$/, "");
  }

  function visibleRect(el) {
    if (!el || !el.isConnected) return null;
    const r = el.getBoundingClientRect();
    if (r.width < 2 || r.height < 2) return null;
    const cs = window.getComputedStyle(el);
    if (cs.visibility === "hidden" || cs.display === "none" || cs.opacity === "0") return null;
    return r;
  }

  function inViewport(r) {
    return r.bottom > 0 && r.right > 0 && r.top < window.innerHeight && r.left < window.innerWidth;
  }

  function findOtpauthInPage() {
    const fields = document.querySelectorAll("input, textarea");
    for (const el of fields) {
      if (host.contains(el)) continue;
      const v = el.value || el.getAttribute("value") || "";
      const m = v.match(/otpauth:\/\/totp\/[^\s"'<>]+/i);
      if (m && visibleRect(el)) return { el: el, uri: cleanUriMatch(m[0]) };
    }
    const links = document.querySelectorAll("a[href]");
    for (const el of links) {
      const h = el.getAttribute("href") || "";
      if (/^otpauth:\/\/totp\//i.test(h) && visibleRect(el)) return { el: el, uri: h };
    }
    if (!document.body) return null;
    const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT, null);
    let node;
    while ((node = walker.nextNode())) {
      const text = node.nodeValue || "";
      if (text.indexOf("otpauth://") < 0) continue;
      const el = node.parentElement;
      if (!el || host.contains(el)) continue;
      const tag = el.tagName;
      if (tag === "SCRIPT" || tag === "STYLE" || tag === "NOSCRIPT") continue;
      const m = (text + " ").match(/otpauth:\/\/totp\/[^\s"'<>]+/i);
      if (!m || !visibleRect(el)) continue;
      return { el: el, uri: cleanUriMatch(m[0]) };
    }
    return null;
  }

  function nearText(el) {
    let p = el.parentElement;
    for (let i = 0; i < 2 && p; i++) {
      const t = (p.innerText || p.textContent || "").slice(0, 300);
      if (t) return t;
      p = p.parentElement;
    }
    return "";
  }

  function findQrCandidate() {
    const els = document.querySelectorAll("img, canvas");
    for (const el of els) {
      if (host.contains(el)) continue;
      const r = visibleRect(el);
      if (!r || !inViewport(r)) continue;
      if (r.width < 60 || r.height < 60) continue;
      if (r.width > 2500 || r.height > 2500) continue;
      const attrs = [
        el.getAttribute("alt"), el.getAttribute("title"), el.getAttribute("aria-label"),
        el.getAttribute("id"), el.getAttribute("name"),
        typeof el.className === "string" ? el.className : ""
      ].join(" ");
      const src = el.tagName === "IMG" ? (el.currentSrc || el.src || "") : "";
      const strong = /(qr|otpauth|totp|authenticator)/i.test(attrs) || /(qr[_-]?code|qrcode)/i.test(src);
      const near = nearText(el);
      const nearQr = /(qr\s*code|qrcode|scan (this|the|with)|otpauth|authenticator app|setup key|set up (an )?authenticator|two[- ]factor|2fa)/i.test(near);
      if (strong || nearQr) return el;
    }
    return null;
  }

  function placeQrFab() {
    if (!qrCandidate) { qrFab.style.display = "none"; return; }
    const el = qrCandidate.el;
    const r = visibleRect(el);
    if (!r) { qrFab.style.display = "none"; return; }
    const w = 96;
    let left = Math.min(Math.max(4, r.right - w + 4), Math.max(4, window.innerWidth - w - 4));
    let top = r.top - 30;
    if (top < 4) top = Math.min(window.innerHeight - 28, r.bottom + 4);
    qrFab.style.left = left + "px";
    qrFab.style.top = top + "px";
    qrFab.style.display = "block";
  }

  function scanForAuth() {
    qrScanTimer = 0;
    if (panel.style.display === "flex") return;
    refreshOtpTarget();
    let found = findOtpauthInPage();
    if (found) {
      found.type = "uri";
      found.key = "uri|" + found.uri;
    } else {
      const qrEl = findQrCandidate();
      if (qrEl) {
        const src = qrEl.tagName === "IMG" ? (qrEl.currentSrc || qrEl.src || "") : "";
        found = { el: qrEl, type: "image", key: "img|" + src + "|" + (qrEl.id || "") + "|" + (qrEl.className && typeof qrEl.className === "string" ? qrEl.className : "") };
      }
    }
    if (!found || (qrDismissKey && found.key === qrDismissKey)) {
      qrCandidate = null;
      qrFab.style.display = "none";
      return;
    }
    qrCandidate = found;
    placeQrFab();
  }

  function queueScan() {
    if (qrScanTimer) clearTimeout(qrScanTimer);
    qrScanTimer = setTimeout(scanForAuth, 500);
  }

  async function decodeQrElement(el) {
    if (!el) return null;
    try {
      if (el.tagName === "CANVAS") {
        const res = CVQr.decodeCanvas(el);
        if (res && res.error) return { error: "Could not read QR canvas" };
        return res;
      }
      if (el.tagName === "IMG") {
        const src = el.currentSrc || el.src || "";
        if (!src) return null;
        let dataUrl = src;
        if (!/^data:/i.test(src)) {
          const f = await bgFetchImage(src);
          if (!f || !f.ok) return { error: (f && f.error) || "Could not load QR image" };
          dataUrl = f.dataUrl;
        }
        return await CVQr.decodeDataUrl(dataUrl);
      }
    } catch (e) {
      return { error: String(e) };
    }
    return null;
  }

  async function addTotpFromUri(uri, key) {
    const trimmed = String(uri || "").trim();
    if (!isTotpUri(trimmed)) { toast("Not an authenticator otpauth://totp URI"); return; }
    const res = await rpc({
      cmd: "totp_add",
      uri: trimmed,
      name: (document.title && document.title.trim()) ? document.title.trim() : currentHost(),
      url: domainPattern(location.href)
    });
    if (res && res.ok) {
      qrDismissKey = key || ("uri|" + trimmed);
      qrCandidate = null;
      qrFab.style.display = "none";
      let msg = (res.action === "updated" ? "Updated" : "Added") + " authenticator key for " + (res.entry_name || currentHost());
      if (res.code) msg += " (code " + res.code + ")";
      toast(msg);
    } else {
      toast((res && res.error && res.error.message) || "Could not save authenticator key");
    }
  }

  qrFab.addEventListener("mousedown", (ev) => ev.preventDefault());
  qrFab.addEventListener("click", async (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    if (!qrCandidate) return;
    const cand = qrCandidate;
    qrFab.disabled = true;
    try {
      if (cand.type === "uri") {
        await addTotpFromUri(cand.uri, cand.key);
      } else {
        const res = await decodeQrElement(cand.el);
        if (!res || res.error) {
          toast((res && res.error) || "Could not read QR code");
        } else if (!isTotpUri(res.data)) {
          toast("QR code does not contain an authenticator key");
        } else {
          await addTotpFromUri(res.data, cand.key);
        }
      }
    } finally {
      qrFab.disabled = false;
    }
  });

  try {
    const mo = new MutationObserver((muts) => {
      for (const m of muts) {
        if (m.target === host || host.contains(m.target)) continue;
        queueScan();
        return;
      }
    });
    mo.observe(document.documentElement || document.body, { childList: true, subtree: true });
  } catch (e) {}
  setInterval(() => {
    if (document.visibilityState === "visible" && panel.style.display !== "flex") {
      scanForAuth();
      refreshOtpTarget();
    }
  }, 3000);
  queueScan();
  refreshOtpTarget();

  fab.addEventListener("mousedown", (ev) => ev.preventDefault());
  fab.addEventListener("click", (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    openPanel();
  });

  panelClose.addEventListener("click", (ev) => { ev.preventDefault(); hidePanel(); });
  search.addEventListener("input", () => renderPanel());
  search.addEventListener("keydown", (ev) => {
    if (ev.key === "Enter" && filteredEntries.length > 0) {
      ev.preventDefault();
      fillEntry(filteredEntries[0]);
    } else if (ev.key === "Escape") {
      ev.preventDefault();
      hidePanel();
    }
  });

  saveDismiss.addEventListener("click", (ev) => { ev.preventDefault(); hideSavePrompt(); });
  saveGo.addEventListener("click", (ev) => {
    ev.preventDefault();
    if (!promptData) return;
    const data = promptData;
    saveGo.disabled = true;
    rpc({
      cmd: "entry_save",
      name: data.name,
      url: data.url,
      username: data.cred.username,
      password: data.cred.password
    }).then((res) => {
      saveGo.disabled = false;
      if (res && res.ok) {
        let msg = res.action === "updated" ? "Updated login in charaVault" : "Saved login to charaVault";
        if (res.login_saved) msg += " (also saved Vaultwarden login for autologin)";
        toast(msg);
      } else {
        toast((res && res.error && res.error.message) || "Could not save login");
      }
      hideSavePrompt();
    });
  });

  chrome.runtime.onMessage.addListener((msg, sender, sendResponse) => {
    if (!msg) return false;
    if (msg.type === "cvFillTotp") {
      const t = otpTarget || findVisibleOtpTarget();
      if (!t) { sendResponse({ ok: false }); return true; }
      otpTarget = t;
      const code = msg.code || "";
      if (!code) {
        fillOtpFromVault().then((res) => {
          if (res && res.ok) toast(res.message);
          sendResponse({ ok: !!(res && res.ok) });
        });
        return true;
      }
      fillOtpCode(t, code).then((ok) => {
        if (ok) toast("Filled code " + code);
        sendResponse({ ok: !!ok });
      });
      return true;
    }
    if (msg.type !== "cvFill") return false;
    const pw = firstVisiblePassword();
    if (!pw) { sendResponse({ ok: false }); return true; }
    activePassword = pw;
    activeUsername = usernameInputFor(pw);
    activeField = pw;
    fillEntry({ username: msg.username || "", password: msg.password || "", name: msg.name || "" });
    sendResponse({ ok: true });
    return true;
  });
})();
