"use strict";

  // Source selections are per airport. Only the native host resolves paths.
  function openAvisoSources() {
    if (!stageFocusedEditorValue()) return;
    const source = state.settings.avisoSource;
    const airport = state.airport;
    const configRevision = state.configRevision;
    const avisoRevision = state.avisoRevision;
    const available = !!source?.selected && source.airport === airport && isAirportCode(airport);
    const previous = document.getElementById("avisoSourcesDialog");
    if (previous?.open) return;
    previous?.remove();
    const make = (tag, className, text) => {
      const element = document.createElement(tag);
      if (className) element.className = className;
      if (text !== undefined) element.textContent = text;
      return element;
    };
    const dialog = make("dialog", "compact-dialog aviso-sources-dialog");
    dialog.id = "avisoSourcesDialog";
    dialog.setAttribute("aria-labelledby", "avisoSourcesTitle");
    const panel = make("section", "panel compact-dialog-panel");
    const heading = make("div", "panel-title");
    const title = make("span", "", available ? "AVISO sources \u2014 " + airport : "AVISO sources");
    title.id = "avisoSourcesTitle";
    const close = make("button", "ui-button ui-button--compact ui-button--icon title-close dialog-close", "\u00d7");
    close.type = "button";
    close.setAttribute("aria-label", "Close");
    close.addEventListener("click", () => dialog.close());
    heading.append(title, close);
    const body = make("div", "compact-dialog-body aviso-sources-body");
    const actions = make("div", "actionbar compact-dialog-actions");
    panel.append(heading, body, actions);
    dialog.append(panel);

    const modes = new Map([["auto", "Automatic"], ["bundled", "Bundled"], ["manual", "Personal"]]);
    const origins = new Map([["cache", "France Ground Layouts"], ["bundled", "Bundled map"],
      ["local", "Local file"], ["github", "GitHub copy"], ["missing", "File unavailable"]]);
    const warn = make("div", "aviso-source-warning");
    warn.setAttribute("role", "alert");
    const canSwitch = () => {
      if (!available || source.airport !== state.airport || airport !== state.hostAirport ||
          configRevision !== state.configRevision || avisoRevision !== state.avisoRevision ||
          source.activePath !== state.settings.avisoSource?.activePath ||
          source.mode !== state.settings.avisoSource?.mode) {
        warn.textContent = "The active airport or map changed. Reopen Sources to continue.";
        return false;
      }
      if (!hostAuthoritativeReady || state.dirty || hasUnappliedEditorInputs() ||
          state.externalEditConflict || pending.save || pending.reload || pending.resource ||
          runtimeCommandPending.size || splitAvisoContext) {
        warn.textContent = "Finish saving or reload pending changes before switching maps.";
        return false;
      }
      return true;
    };
    const select = mode => {
      if (!canSwitch()) return;
      const id = postBridge("aviso.source", { airport, mode, configRevision, avisoRevision });
      if (!id) { warn.textContent = "The map request could not be sent."; return; }
      pending.reload = id;
      armPendingTimeout("reload", id);
      updateCommandState();
      setStatus("Loading " + airport + " AVISO\u2026", "info");
      dialog.close();
    };
    if (available) {
      const status = make("div", "aviso-source-current");
      status.append(make("strong", "", origins.get(source.origin) || "AVISO map"));
      const path = make("div", "aviso-source-path", source.activePath || "No file available");
      path.title = source.activePath || "";
      status.append(path);
      body.append(status);
      const addRow = (mode, detail, usable) => {
        const row = make("div", "aviso-source-row");
        const label = make("div", "aviso-source-info");
        const description = make("span", "", detail);
        description.title = detail;
        label.append(make("strong", "", modes.get(mode)), description);
        const active = source.mode === mode;
        const button = make("button", "ui-button", active ? "Active" : usable ? "Use" : "Unavailable");
        button.dataset.sourceMode = mode;
        button.type = "button";
        button.setAttribute("aria-label", modes.get(mode) + " \u00b7 " + button.textContent);
        button.disabled = active || !usable;
        button.addEventListener("click", () => select(mode));
        row.classList.toggle("is-active", active);
        row.append(label, button);
        body.append(row);
      };
      addRow("auto", source.hasCache
        ? "France Ground Layouts" + (source.snapshot ? " \u00b7 " + source.snapshot : "") + " with bundled fallback"
        : source.hasBundle ? "Bundled until a download is available" : "No local snapshot",
        source.hasCache || source.hasBundle);
      addRow("bundled", "Map included with this version of vSMR", source.hasBundle);
      if (source.manualPath) addRow("manual", source.manualPath, source.hasManual);
      body.append(make("div", "aviso-source-hint",
        "Switching keeps personal files and visibility settings for " + airport + "."));
      const others = Object.entries(source.otherAirports || {}).filter(([code, mode]) =>
        isAirportCode(code) && modes.has(mode) && code !== airport);
      if (others.length) body.append(make("div", "aviso-source-others", "Other open airports \u00b7 " +
        others.map(([code, mode]) => code + " " + modes.get(mode)).join(" \u00b7 ")));
    } else {
      body.append(make("div", "aviso-source-hint",
        "Select an airport in the Runtime Menu before choosing an AVISO source."));
    }
    body.append(warn);
    for (const [kind, caption] of [["computer", "Computer\u2026"], ["github", "GitHub\u2026"]]) {
      const button = make("button", "ui-button", caption);
      button.type = "button";
      button.dataset.sourceImport = kind;
      button.disabled = !available;
      button.addEventListener("click", () => {
        if (!canSwitch()) return;
        dialog.close();
        document.querySelector('[data-action="load-aviso-' + kind + '"]')?.click();
      });
      actions.append(button);
    }
    document.body.append(dialog);
    dialog.addEventListener("close", () => dialog.remove(), { once: true });
    dialog.showModal();
  }

  document.getElementById("avisoSourcesButton")?.addEventListener("click", openAvisoSources);
