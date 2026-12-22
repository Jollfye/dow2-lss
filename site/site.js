(function () {
  "use strict";

  const SITE_CONFIG = Object.freeze({
    kofiUrl: "https://ko-fi.com/jollfye",
    releasesBaseUrl: "https://github.com/Jollfye/dow2-lss/releases/latest",
    lssZipUrl: "https://github.com/Jollfye/dow2-lss/releases/latest/download/LSS.zip",
    lssFsZipUrl: "https://github.com/Jollfye/dow2-lss/releases/latest/download/LSSFS.zip",
    sha256Url: "https://github.com/Jollfye/dow2-lss/releases/latest/download/SHA256SUMS.txt",
    repoUrl: "https://github.com/Jollfye/dow2-lss",
    issuesUrl: "https://github.com/Jollfye/dow2-lss/issues/new/choose",
    playerGuideUrl: "https://github.com/Jollfye/dow2-lss/blob/main/docs/player/PLAYER_GUIDE.md",
    allureUrl: "./allure/",
    discordServerUrl: "https://discord.gg/8ZEjjFJNh2",
    youtubeUrl: "https://youtu.be/lV0b70jDQfM",
    youtubeEmbedUrl: "https://www.youtube-nocookie.com/embed/lV0b70jDQfM?autoplay=1&rel=0",
    fsDiscordUrl: "https://discord.gg/sHh8XpHWvm",
    fsPatreonUrl: "https://www.patreon.com/c/ScenarioGames",
    fsModdbUrl: "https://www.moddb.com/mods/final-stand-mod-for-dow2-retribution",
    fsGithubUrl: "https://github.com/Noobulater/finalstand-release"
  });

  const STORAGE_KEY = "lss_site_lang";
  const DEFAULT_LANG = "en";

  function safeStorageGet(key) {
    try {
      return window.localStorage ? window.localStorage.getItem(key) : null;
    } catch (_err) {
      return null;
    }
  }

  function safeStorageSet(key, val) {
    try {
      if (window.localStorage) window.localStorage.setItem(key, val);
    } catch (_err) {
      // Ignore private-mode storage restrictions.
    }
  }

  function pickInitialLocale(catalog) {
    try {
      const params = new URLSearchParams(window.location.search);
      const q = params.get("lang");
      if (q && Object.prototype.hasOwnProperty.call(catalog, q)) return q;
    } catch (_err) {
      // Ignore URLSearchParams error.
    }
    const saved = safeStorageGet(STORAGE_KEY);
    if (saved && Object.prototype.hasOwnProperty.call(catalog, saved)) return saved;
    return DEFAULT_LANG;
  }

  function bindConfigLinks() {
    document.querySelectorAll("[data-config-href]").forEach(function (el) {
      const key = el.getAttribute("data-config-href");
      if (key && Object.prototype.hasOwnProperty.call(SITE_CONFIG, key)) {
        el.setAttribute("href", SITE_CONFIG[key]);
      }
    });
  }

  function init() {
    const catalog = window.LSS_I18N || {};
    const enDict = catalog.en || {};
    const langSelect = document.getElementById("lang-select");

    bindConfigLinks();

    if (langSelect) {
      Object.keys(catalog).forEach(function (code) {
        const opt = document.createElement("option");
        opt.value = code;
        opt.textContent = catalog[code].name || code;
        langSelect.appendChild(opt);
      });
    }

    let currentLang = pickInitialLocale(catalog);

    function applyLocale(code) {
      const dict = catalog[code] || enDict;
      currentLang = Object.prototype.hasOwnProperty.call(catalog, code) ? code : DEFAULT_LANG;
      document.documentElement.setAttribute("lang", currentLang);
      if (dict.page_title) document.title = dict.page_title;
      if (langSelect) langSelect.value = currentLang;

      document.querySelectorAll("[data-i18n]").forEach(function (el) {
        const key = el.getAttribute("data-i18n");
        if (!key) return;
        const val = dict[key] || enDict[key];
        if (val) el.textContent = val;
      });
    }

    if (langSelect) {
      langSelect.addEventListener("change", function () {
        const chosen = langSelect.value;
        safeStorageSet(STORAGE_KEY, chosen);
        applyLocale(chosen);
        if (lightbox && !lightbox.classList.contains("hidden")) {
          renderLightboxAt(activeIndex);
        }
      });
    }

    // Privacy-friendly click-to-play YouTube facade (zero external requests on initial load)
    const videoTrigger = document.getElementById("video-play-trigger");
    if (videoTrigger) {
      videoTrigger.addEventListener("click", function () {
        const frame = videoTrigger.closest(".video-frame");
        if (!frame) return;
        const iframe = document.createElement("iframe");
        iframe.setAttribute("src", SITE_CONFIG.youtubeEmbedUrl);
        iframe.setAttribute("title", "Last Stand Solo v1.0 Showcase Video");
        iframe.setAttribute("allow", "accelerometer; autoplay; clipboard-write; encrypted-media; gyroscope; picture-in-picture; web-share");
        iframe.setAttribute("allowfullscreen", "");
        iframe.setAttribute("referrerpolicy", "strict-origin-when-cross-origin");
        frame.textContent = "";
        frame.appendChild(iframe);
      });
    }

    // Showcase stage & edition filtering
    const galleryGrid = document.querySelector(".gallery-grid");
    const stageButtons = Array.prototype.slice.call(document.querySelectorAll(".stage-btn[data-stage]"));
    const filterButtons = Array.prototype.slice.call(document.querySelectorAll(".tab-btn[data-filter]"));
    const shotCards = Array.prototype.slice.call(document.querySelectorAll(".shot-card[data-variant]"));
    let activeStage = "highlights";
    let activeFilter = "all";

    function matchesEdition(card, filter) {
      const variant = card.getAttribute("data-variant");
      return filter === "all" || variant === "both" || variant === filter;
    }

    function matchesStage(card, stage) {
      if (stage === "all") return true;
      const stages = (card.getAttribute("data-stages") || "").trim().split(/\s+/);
      return stages.indexOf(stage) !== -1;
    }

    function updateGallery() {
      document.body.setAttribute("data-theme", activeFilter === "lssfs" ? "lssfs" : "lss");

      stageButtons.forEach(function (btn) {
        const stage = btn.getAttribute("data-stage") || "all";
        const active = stage === activeStage;
        btn.classList.toggle("active", active);
        btn.setAttribute("aria-selected", active ? "true" : "false");

        const countEl = btn.querySelector(".stage-count");
        if (countEl) {
          let count = 0;
          shotCards.forEach(function (card) {
            if (matchesEdition(card, activeFilter) && matchesStage(card, stage)) count++;
          });
          countEl.textContent = String(count);
        }
      });

      filterButtons.forEach(function (btn) {
        const active = btn.getAttribute("data-filter") === activeFilter;
        btn.classList.toggle("active", active);
        btn.setAttribute("aria-pressed", active ? "true" : "false");
      });

      let visibleCount = 0;
      shotCards.forEach(function (card) {
        const visible = matchesEdition(card, activeFilter) && matchesStage(card, activeStage);
        card.classList.toggle("hidden-card", !visible);
        if (visible) visibleCount++;
      });

      if (galleryGrid) {
        galleryGrid.classList.toggle("single-card", visibleCount === 1);
      }
    }

    stageButtons.forEach(function (btn) {
      btn.addEventListener("click", function () {
        activeStage = btn.getAttribute("data-stage") || "highlights";
        updateGallery();
      });
    });

    filterButtons.forEach(function (btn) {
      btn.addEventListener("click", function () {
        activeFilter = btn.getAttribute("data-filter") || "all";
        updateGallery();
      });
    });

    // Lightbox modal
    const lightbox = document.getElementById("lightbox");
    const lbImg = document.getElementById("lightbox-img");
    const lbTitle = document.getElementById("lightbox-title");
    const lbCaption = document.getElementById("lightbox-caption");
    const lbPrev = document.getElementById("lightbox-prev");
    const lbNext = document.getElementById("lightbox-next");
    const lbClose = document.getElementById("lightbox-close");
    let visibleTriggers = [];
    let activeIndex = 0;
    let lastTrigger = null;

    function getVisibleTriggers() {
      return shotCards
        .filter(function (c) { return !c.classList.contains("hidden-card"); })
        .map(function (c) { return c.querySelector(".shot-trigger"); })
        .filter(Boolean);
    }

    function renderLightboxAt(index) {
      if (!visibleTriggers.length) return;
      activeIndex = (index + visibleTriggers.length) % visibleTriggers.length;
      const trigger = visibleTriggers[activeIndex];
      const card = trigger.closest(".shot-card");
      const img = trigger.querySelector("img");
      const titleEl = card ? card.querySelector("h3") : null;
      const descEl = card ? card.querySelector(".shot-body p") : null;

      if (lbImg && img) {
        lbImg.setAttribute("src", img.getAttribute("src") || "");
        lbImg.setAttribute("alt", titleEl ? titleEl.textContent : img.getAttribute("alt") || "");
      }
      if (lbTitle) lbTitle.textContent = titleEl ? titleEl.textContent : "";
      if (lbCaption) lbCaption.textContent = descEl ? descEl.textContent : "";
    }

    function openLightbox(trigger) {
      if (!lightbox) return;
      visibleTriggers = getVisibleTriggers();
      const idx = visibleTriggers.indexOf(trigger);
      lastTrigger = trigger;
      renderLightboxAt(idx >= 0 ? idx : 0);
      lightbox.classList.remove("hidden");
      document.body.style.overflow = "hidden";
      if (lbClose) lbClose.focus();
    }

    function closeLightbox() {
      if (!lightbox || lightbox.classList.contains("hidden")) return;
      lightbox.classList.add("hidden");
      document.body.style.overflow = "";
      if (lastTrigger && typeof lastTrigger.focus === "function") {
        lastTrigger.focus();
      }
    }

    shotCards.forEach(function (card) {
      const trigger = card.querySelector(".shot-trigger");
      if (trigger) {
        trigger.addEventListener("click", function () {
          openLightbox(trigger);
        });
      }
    });

    if (lbPrev) {
      lbPrev.addEventListener("click", function () {
        renderLightboxAt(activeIndex - 1);
      });
    }
    if (lbNext) {
      lbNext.addEventListener("click", function () {
        renderLightboxAt(activeIndex + 1);
      });
    }
    if (lbClose) {
      lbClose.addEventListener("click", closeLightbox);
    }
    if (lightbox) {
      lightbox.addEventListener("click", function (ev) {
        if (ev.target === lightbox) closeLightbox();
      });
    }

    document.addEventListener("keydown", function (ev) {
      if (!lightbox || lightbox.classList.contains("hidden")) return;
      if (ev.key === "Escape") closeLightbox();
      else if (ev.key === "ArrowLeft") renderLightboxAt(activeIndex - 1);
      else if (ev.key === "ArrowRight") renderLightboxAt(activeIndex + 1);
    });

    applyLocale(currentLang);
    updateGallery();
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init);
  } else {
    init();
  }
})();
