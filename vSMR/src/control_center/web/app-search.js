"use strict";

  function searchText(value) {
    return value.normalize("NFD").replace(/[\u0300-\u036f]/g, "")
      .replace(/([a-z])([A-Z])/g, "$1 $2").toLowerCase().replace(/[^a-z0-9]+/g, " ").trim();
  }

  function indexSettings() {
    const entries = [];
    function add(label, page, selector, tab = "", keywords = "") {
      const section = [PAGE_TITLES[page], PROFILE_TITLES[tab] || humanize(tab)].filter(Boolean).join(" / ");
      const terms = searchText([label, section, keywords].join(" "));
      entries.push({ label, section, terms, page, tab, selector });
    }
    for (const [page, label] of Object.entries(PAGE_TITLES))
      add(label, page, '[data-page="' + page + '"]');
    for (const [tab, label] of Object.entries(PROFILE_TITLES))
      add(label, "display", '[data-profile-tab="' + tab + '"]', tab);
    for (const tab of ["geometry", "text"])
      add(humanize(tab), "aviso", '[data-aviso-view="' + tab + '"]', tab);
    for (const label of $$(".page-stack label")) {
      const control = $("input[id],select[id],textarea[id]", label);
      const caption = $("span", label)?.textContent.trim();
      if (!control || !caption || label.closest("dialog, #ruleSimulator")) continue;
      const page = label.closest("[data-page-panel]").dataset.pagePanel;
      const tab = label.closest("[data-profile-panel]")?.dataset.profilePanel ||
        label.closest("[data-aviso-view-panel]")?.dataset.avisoViewPanel;
      const heading = label.closest("fieldset")?.querySelector("legend")?.textContent;
      const options = control.matches("select") ? [...control.options].map(opt => opt.text).join(" ") : "";
      add(caption, page, "#" + CSS.escape(control.id), tab,
        [control.id, label.title, heading, options].join(" "));
    }
    for (const button of $$('[data-page-panel="settings"] button, .aviso-toolbar button[data-action]')) {
      if (button.hidden || !button.textContent.trim() || button.closest("dialog")) continue;
      const page = button.closest("[data-page-panel]").dataset.pagePanel;
      const file = button.closest(".settings-file-row")?.querySelector("strong")?.textContent;
      const heading = button.closest('[role="group"]')?.getAttribute("aria-label") || file;
      const label = [heading, button.textContent.trim()].filter(Boolean).join(" / ");
      const attr = ["data-ui-color-theme", "data-aviso-color-palette", "data-action"].find(k => button.hasAttribute(k));
      if (!button.id && !attr) continue;
      const selector = button.id ? "#" + CSS.escape(button.id) : "[" + attr + '="' + CSS.escape(button.getAttribute(attr)) + '"]';
      add(label, page, selector, "", [button.title, button.dataset.action, button.id].join(" "));
    }
    for (const type of ALERT_TYPES) add(type, "alerts", '[data-alert-type="' + type + '"]', "", "RIMCAS runway alerts");
    add("Conflict timing", "alerts", "#alertTimerNormal input", "", "timer LVP");
    add("RIMCAS runways", "alerts", "#alertRunwayTable", "", "closed arrival departure");
    add("Automatic updates", "settings", "#updateChannel", "", "updater");
    add("EuroScope alias file", "settings", "#settingsAliasFile");
    add("AVISO GeoJSON source", "settings", "#settingsAvisoFile", "", "map path");
    add("Profiles source", "settings", "#settingsProfileFile", "", "file path");
    return entries;
  }

  function bindEditorTools() {
    const dialog = $("#settingSearchDialog");
    const search = $("#settingSearch");
    const list = $("#settingMatches");
    let entries = [], matches = [], selected = 0;
    let highlighted = null;
    let highlightTimer = 0;

    function selectResult(index) {
      if (!matches.length) return;
      selected = (index + matches.length) % matches.length;
      const option = list.children[selected];
      list.querySelector('[aria-selected="true"]')?.setAttribute("aria-selected", "false");
      option.setAttribute("aria-selected", "true");
      search.setAttribute("aria-activedescendant", option.id);
      option.scrollIntoView({ block: "nearest" });
    }

    function filterSettings() {
      const query = searchText(search.value);
      const terms = query.split(" ");
      const score = item => {
        const label = searchText(item.label);
        return label === query ? 0 : label.startsWith(query) ? 1 : label.includes(query) ? 2 : 3;
      };
      matches = entries.filter(item => terms.every(word => item.terms.includes(word)));
      if (query) matches.sort((a, b) => score(a) - score(b));
      list.replaceChildren();
      search.removeAttribute("aria-activedescendant");
      matches.forEach((item, index) => {
        const row = document.createElement("div");
        row.id = "settingResult" + index;
        row.setAttribute("role", "option");
        row.dataset.index = index;
        const path = document.createElement("span");
        path.textContent = item.section === item.label ? "" : item.section;
        row.append(item.label, path);
        list.append(row);
      });
      $("#settingSearchHint").textContent = matches.length
        ? matches.length + (matches.length === 1 ? " match" : " matches") + " · ↑ ↓ to select · Enter to open · Esc to close"
        : "No settings found. Try a shorter search.";
      selectResult(0);
    }

    function openSearch() {
      if (dialog.open) { search.select(); return; }
      if (!state.ui.controlCenterOpen || $("dialog[open]") || !hostAuthoritativeReady ||
          workspaceBusyMessage() || !stageFocusedEditorValue()) return;
      entries = indexSettings();
      search.value = "";
      dialog.showModal();
      search.focus();
      filterSettings();
    }

    function openResult(index) {
      const item = matches[index];
      if (!item || workspaceBusyMessage() || !hostAuthoritativeReady) return;
      dialog.close();
      if (item.page === "aviso" && item.tab) state.ui.avisoView = item.tab;
      if (item.page === "display" && item.tab) {
        state.ui.profileTab = item.tab;
        syncProfileTabSelection();
      }
      setPage(item.page);
      const control = $(item.selector);
      // Search reveals a setting. It never clicks a destructive action.
      const target = control?.getClientRects().length ? control : $('.rail-button[data-page="' + item.page + '"]');
      target.focus({ preventScroll: true });
      highlighted?.classList.remove("setting-found");
      highlighted = target.closest("label") || target;
      highlighted.scrollIntoView({ block: "nearest", inline: "nearest" });
      highlighted.classList.add("setting-found");
      clearTimeout(highlightTimer);
      highlightTimer = setTimeout(() => highlighted?.classList.remove("setting-found"), 2000);
    }

    $("#findSetting").addEventListener("click", openSearch);
    $("#closeSettingSearch").addEventListener("click", () => dialog.close());
    $("#undoEdit").addEventListener("click", () => stepHistory());
    $("#redoEdit").addEventListener("click", () => stepHistory(true));
    search.addEventListener("input", filterSettings);
    list.addEventListener("click", event => {
      const row = event.target.closest("[data-index]");
      if (row) openResult(Number(row.dataset.index));
    });
    search.addEventListener("keydown", event => {
      if (event.isComposing || !["ArrowDown", "ArrowUp", "Enter", "Escape"].includes(event.key)) return;
      event.preventDefault();
      event.stopPropagation();
      if (event.key === "Escape") dialog.close();
      else if (event.key === "Enter") openResult(selected);
      else selectResult(selected + (event.key === "ArrowDown" ? 1 : -1));
    });
    document.addEventListener("keydown", event => {
      if (event.defaultPrevented || !event.ctrlKey || event.altKey || event.isComposing ||
          !state.ui.controlCenterOpen || ($("dialog[open]") && !dialog.open)) return;
      const key = event.key.toLowerCase();
      if (key === "f") {
        event.preventDefault();
        openSearch();
      } else if (key === "z" || key === "y") {
        if (event.target.isContentEditable || event.target.closest?.(
          'textarea, input:not([type="checkbox"]):not([type="radio"]):not([type="range"])'
        )) return;
        event.preventDefault();
        stepHistory(key === "y" || event.shiftKey);
      }
    });
  }
