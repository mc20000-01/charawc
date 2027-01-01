/* charaVault TOTP helpers: parse otpauth:// URIs and base32 secrets, generate 6-digit codes. */
(function (global) {
  "use strict";
  const B32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

  function cleanSecret(s) {
    if (!s) return null;
    let out = "";
    for (const ch of String(s).toUpperCase()) {
      if (ch === " " || ch === "-" || ch === "=" || ch === "\t" || ch === "\n" || ch === "\r") continue;
      if (B32.indexOf(ch) < 0) return null;
      out += ch;
    }
    return out;
  }

  function decodeBase32(secret) {
    let bits = 0, acc = 0;
    const out = [];
    for (const ch of secret) {
      const v = B32.indexOf(ch);
      if (v < 0) continue;
      acc = (acc << 5) | v;
      bits += 5;
      if (bits >= 8) {
        bits -= 8;
        out.push((acc >> bits) & 0xff);
      }
    }
    return new Uint8Array(out);
  }

  function decodePart(s) {
    try { return decodeURIComponent(String(s || "").replace(/\+/g, " ")); }
    catch (e) { return String(s || ""); }
  }

  function parse(input) {
    let s = String(input || "").trim();
    if (!s) return null;
    let secret = null, label = "", issuer = "";
    let digits = 6, period = 30, algorithm = "SHA1";
    let uri = null;
    if (/^otpauth:\/\//i.test(s)) {
      let u;
      try { u = new URL(s); } catch (e) { return null; }
      if ((u.hostname || "").toLowerCase() !== "totp") return null;
      secret = u.searchParams.get("secret");
      label = decodePart((u.pathname || "").replace(/^\//, ""));
      issuer = u.searchParams.get("issuer") || "";
      const d = parseInt(u.searchParams.get("digits") || "6", 10);
      if (d >= 6 && d <= 10) digits = d;
      const p = parseInt(u.searchParams.get("period") || "30", 10);
      if (p > 0) period = p;
      const a = (u.searchParams.get("algorithm") || "SHA1").toUpperCase();
      if (a === "SHA256" || a === "SHA512") algorithm = a;
      uri = s;
    } else {
      secret = s;
    }
    const clean = cleanSecret(secret);
    if (!clean || clean.length < 8) return null;
    return { secret: clean, label: label, issuer: issuer, digits: digits, period: period, algorithm: algorithm, uri: uri };
  }

  const HASHES = { SHA1: "SHA-1", SHA256: "SHA-256", SHA512: "SHA-512" };

  async function code(parsed, nowMs) {
    if (!parsed) return null;
    const now = typeof nowMs === "number" ? nowMs : Date.now();
    const counter = Math.floor(now / 1000 / parsed.period);
    const buf = new ArrayBuffer(8);
    const dv = new DataView(buf);
    dv.setUint32(0, Math.floor(counter / 0x100000000));
    dv.setUint32(4, counter >>> 0);
    const keyBytes = decodeBase32(parsed.secret);
    const key = await crypto.subtle.importKey(
      "raw", keyBytes, { name: "HMAC", hash: HASHES[parsed.algorithm] || "SHA-1" }, false, ["sign"]
    );
    const sig = new Uint8Array(await crypto.subtle.sign("HMAC", key, buf));
    const off = sig[sig.length - 1] & 0x0f;
    const bin = ((sig[off] & 0x7f) << 24) | (sig[off + 1] << 16) | (sig[off + 2] << 8) | sig[off + 3];
    const mod = Math.pow(10, parsed.digits);
    return String(bin % mod).padStart(parsed.digits, "0");
  }

  function remaining(period, nowMs) {
    const now = typeof nowMs === "number" ? nowMs : Date.now();
    const p = period || 30;
    return p - (Math.floor(now / 1000) % p);
  }

  function displayName(parsed, fallback) {
    if (!parsed) return fallback || "Authenticator";
    if (parsed.label) return parsed.label;
    if (parsed.issuer) return parsed.issuer;
    return fallback || "Authenticator";
  }

  global.CVTotp = { parse: parse, code: code, remaining: remaining, displayName: displayName };
})(typeof window !== "undefined" ? window : self);
