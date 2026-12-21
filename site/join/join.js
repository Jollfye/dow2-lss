(function () {
  "use strict";

  const RELEASE_DOWNLOAD_URLS = Object.freeze({
    lss: "https://github.com/Jollfye/dow2-lss/releases/latest",
    lssfs: "https://github.com/Jollfye/dow2-lss/releases/latest",
  });

  const ALLOWED_SCHEMES = Object.freeze({
    lss: "dow2lss",
    lssfs: "dow2lssfs",
  });

  const STRICT_HASH_RE = /^#([0-9a-fA-F]{1,8})$/;

  function parseLobbyCodeFromHash(hash) {
    if (typeof hash !== "string") return null;
    const match = STRICT_HASH_RE.exec(hash);
    if (!match) return null;
    const numeric = parseInt(match[1], 16);
    if (!Number.isFinite(numeric) || numeric <= 0 || numeric > 0xffffffff) {
      return null;
    }
    return numeric.toString(16).padStart(8, "0");
  }

  function fallbackCopyText(text) {
    const area = document.createElement("textarea");
    area.value = text;
    area.setAttribute("readonly", "");
    area.style.position = "fixed";
    area.style.left = "-9999px";
    document.body.appendChild(area);
    area.select();
    let ok = false;
    try {
      ok = document.execCommand("copy");
    } catch (_err) {
      ok = false;
    }
    document.body.removeChild(area);
    return ok;
  }

  function copyCode(text) {
    if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
      return navigator.clipboard.writeText(text).then(
        function () { return true; },
        function () { return fallbackCopyText(text); }
      );
    }
    return Promise.resolve(fallbackCopyText(text));
  }

  function shouldAutoRedirect() {
    try {
      const params = new URLSearchParams(window.location.search);
      return params.get("noauto") !== "1";
    } catch (_err) {
      return true;
    }
  }

  function init() {
    const body = document.body;
    const mod = body ? body.getAttribute("data-mod") : "";
    const scheme = ALLOWED_SCHEMES[mod];
    const launcherName = (body && body.getAttribute("data-launcher-name")) || "Launcher";

    const validSection = document.getElementById("valid-section");
    const errorSection = document.getElementById("error-section");
    const errorDetail = document.getElementById("error-detail");
    const codeDisplay = document.getElementById("lobby-code");
    const openBtn = document.getElementById("open-launcher-btn");
    const copyBtn = document.getElementById("copy-code-btn");
    const copyBtnLabel = document.getElementById("copy-code-label");
    const downloadLinks = document.querySelectorAll("[data-download-launcher]");
    const statusText = document.getElementById("status-text");

    const downloadUrl = RELEASE_DOWNLOAD_URLS[mod] || RELEASE_DOWNLOAD_URLS.lss;
    downloadLinks.forEach(function (link) {
      link.setAttribute("href", downloadUrl);
    });

    let activeCode = null;
    let lastAttemptedUri = null;
    let copyResetTimer = null;

    function applyHash(allowRedirect) {
      const rawHash = window.location.hash || "";
      const code = scheme ? parseLobbyCodeFromHash(rawHash) : null;
      activeCode = code;

      if (!code) {
        if (validSection) validSection.classList.add("hidden");
        if (errorSection) errorSection.classList.remove("hidden");
        if (errorDetail) {
          errorDetail.textContent = rawHash
            ? "The invite code in the URL fragment is invalid. Expected 1 to 8 non-zero hexadecimal characters (for example #857f0565)."
            : "No lobby invite code was found in the URL fragment (expected # followed by an 8-character code such as #857f0565).";
        }
        if (openBtn) openBtn.removeAttribute("href");
        return;
      }

      const customUri = scheme + "://join/" + code;

      if (errorSection) errorSection.classList.add("hidden");
      if (validSection) validSection.classList.remove("hidden");
      if (codeDisplay) codeDisplay.textContent = code;
      if (openBtn) openBtn.setAttribute("href", customUri);
      if (copyBtnLabel) {
        copyBtnLabel.textContent = "Copy Join Code (" + code + ")";
      }
      if (statusText) {
        statusText.textContent =
          "Ready to hand off lobby " + code + " to " + launcherName +
          ". If your browser did not open it automatically, click the button below.";
      }

      if (allowRedirect && shouldAutoRedirect() && lastAttemptedUri !== customUri) {
        lastAttemptedUri = customUri;
        try {
          window.location.href = customUri;
        } catch (_err) {
          // User can click the explicit primary link button to satisfy browser gesture checks.
        }
      }
    }

    if (copyBtn) {
      copyBtn.addEventListener("click", function () {
        if (!activeCode) return;
        const codeToCopy = activeCode;
        copyCode(codeToCopy).then(function (ok) {
          if (!copyBtnLabel) return;
          if (copyResetTimer) window.clearTimeout(copyResetTimer);
          if (ok) {
            copyBtn.classList.add("btn-copied");
            copyBtnLabel.textContent = "Copied!";
          } else {
            copyBtnLabel.textContent = "Copy manually: " + codeToCopy;
          }
          copyResetTimer = window.setTimeout(function () {
            copyBtn.classList.remove("btn-copied");
            if (activeCode) {
              copyBtnLabel.textContent = "Copy Join Code (" + activeCode + ")";
            }
          }, 2000);
        });
      });
    }

    window.addEventListener("hashchange", function () {
      applyHash(false);
    });

    applyHash(true);
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init);
  } else {
    init();
  }
})();
