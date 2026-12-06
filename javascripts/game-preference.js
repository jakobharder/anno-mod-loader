(() => {
  const storageKey = "anno-mod-loader.game";
  const games = new Set(["117", "1800", "2070"]);
  let preference = "117";

  try {
    const saved = localStorage.getItem(storageKey);
    if (games.has(saved)) preference = saved;
  } catch (_) {
    // The control still works when browser storage is unavailable.
  }

  function applyPreference(respectAnchor) {
    let target;
    if (respectAnchor && location.hash) {
      try {
        target = document.getElementById(decodeURIComponent(location.hash.slice(1)));
      } catch (_) {
        // A malformed fragment must not prevent the default from being applied.
      }
    }

    for (const set of document.querySelectorAll(".tabbed-set")) {
      // An explicit link to an example takes precedence over the saved default.
      if (target && set.contains(target)) continue;

      let best;
      let bestScore = 0;
      for (const input of set.querySelectorAll(":scope > input[type=radio]")) {
        const label = document.querySelector(`label[for="${CSS.escape(input.id)}"]`);
        if (!label) continue;
        const supported = new Set(label.textContent.match(/\b(?:117|1800|2070)\b/g) || []);
        const score = supported.has(preference) ? (supported.size === 1 ? 2 : 1) : 0;
        if (score > bestScore) {
          best = input;
          bestScore = score;
        }
      }
      // Keep ordinary Input/Result and Current/Deprecated tabs untouched.
      if (best && !best.checked) best.click();
    }
  }

  function updateControl(control) {
    for (const choice of control.querySelectorAll("button[data-game]")) {
      const selected = choice.dataset.game === preference;
      choice.setAttribute("aria-pressed", String(selected));
      if (selected) {
        control.querySelector(".game-preference__current").replaceChildren(
          ...Array.from(choice.children, child => child.cloneNode(true))
        );
        control.querySelector("summary").setAttribute("aria-label", `Default game for examples: Anno ${preference}`);
      }
    }
  }

  function initialize() {
    let control = document.querySelector(".game-preference");
    if (!control) {
      const template = document.getElementById("game-preference-template");
      const title = document.querySelector(".md-header__title");
      if (!template || !title) return;
      control = template.content.firstElementChild.cloneNode(true);
      title.after(control);
      control.addEventListener("click", event => {
        const choice = event.target.closest("button[data-game]");
        if (!choice || !games.has(choice.dataset.game)) return;
        preference = choice.dataset.game;
        try {
          localStorage.setItem(storageKey, preference);
        } catch (_) {
          // Keep the preference for this page even if it cannot be saved.
        }
        updateControl(control);
        control.open = false;
        control.querySelector("summary").focus();
        applyPreference(false);
      });
      control.addEventListener("keydown", event => {
        if (event.key === "Escape") {
          control.open = false;
          control.querySelector("summary").focus();
        }
      });
      control.addEventListener("focusout", event => {
        // Safari may omit the next focus target when a menu choice is clicked.
        // Outside clicks are handled separately; keep choices available for click.
        if (event.relatedTarget && !control.contains(event.relatedTarget)) control.open = false;
      });
      document.addEventListener("click", event => {
        if (!control.contains(event.target)) control.open = false;
      });
    }
    updateControl(control);
    applyPreference(true);
  }

  if (typeof document$ !== "undefined") {
    document$.subscribe(initialize);
  } else if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", initialize, { once: true });
  } else {
    initialize();
  }
})();
