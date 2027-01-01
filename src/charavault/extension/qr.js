/* charaVault QR helpers: decode PNG/JPEG/blobs/canvas images with jsQR. */
(function (global) {
  "use strict";

  function decodeCanvas(canvas) {
    if (!canvas || typeof jsQR !== "function") return null;
    const w = canvas.width, h = canvas.height;
    if (!w || !h) return null;
    const ctx = canvas.getContext("2d", { willReadFrequently: true });
    let data;
    try { data = ctx.getImageData(0, 0, w, h); }
    catch (e) { return { error: "canvas-tainted" }; }
    const r = jsQR(data.data, w, h, { inversionAttempts: "attemptBoth" });
    return r && r.data ? { data: r.data } : null;
  }

  function drawAndDecode(source, w, h, targetW, targetH) {
    const canvas = document.createElement("canvas");
    canvas.width = targetW;
    canvas.height = targetH;
    const ctx = canvas.getContext("2d", { willReadFrequently: true });
    ctx.fillStyle = "#fff";
    ctx.fillRect(0, 0, targetW, targetH);
    ctx.imageSmoothingEnabled = true;
    try { ctx.drawImage(source, 0, 0, targetW, targetH); }
    catch (e) { return null; }
    return decodeCanvas(canvas);
  }

  function decodeDrawable(source, w, h) {
    if (!source || !w || !h) return null;
    const max = 1024;
    let tw = w, th = h;
    if (Math.max(w, h) > max) {
      const scale = max / Math.max(w, h);
      tw = Math.max(1, Math.round(w * scale));
      th = Math.max(1, Math.round(h * scale));
    }
    let res = drawAndDecode(source, w, h, tw, th);
    if (res && res.data) return res;
    if (tw !== w || th !== h) {
      const full = drawAndDecode(source, w, h, w, h);
      if (full && full.data) return full;
    }
    return res;
  }

  function dataUrlToBlob(dataUrl) {
    const parts = String(dataUrl || "").split(",");
    if (parts.length < 2) throw new Error("Bad image data");
    const mime = (parts[0].match(/data:([^;]+)/) || [])[1] || "image/png";
    const bin = atob(parts[1]);
    const arr = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) arr[i] = bin.charCodeAt(i);
    return new Blob([arr], { type: mime });
  }

  async function decodeBlob(blob) {
    let bmp;
    try { bmp = await createImageBitmap(blob); }
    catch (e) { return null; }
    try { return decodeDrawable(bmp, bmp.width, bmp.height); }
    finally { if (bmp.close) bmp.close(); }
  }

  async function decodeDataUrl(dataUrl) {
    try { return await decodeBlob(dataUrlToBlob(dataUrl)); }
    catch (e) { return null; }
  }

  global.CVQr = {
    decodeCanvas: decodeCanvas,
    decodeDrawable: decodeDrawable,
    decodeBlob: decodeBlob,
    decodeDataUrl: decodeDataUrl,
    dataUrlToBlob: dataUrlToBlob
  };
})(typeof window !== "undefined" ? window : self);
