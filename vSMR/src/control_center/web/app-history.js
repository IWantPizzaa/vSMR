"use strict";

  // Only edits made in this workspace belong to its history. A source change
  // starts a new timeline. File paths, revisions and connection state never
  // travel back in time with a user's settings.
  const historyLimit = 40;
  const historyCharLimit = 12 * 1024 * 1024;
  const editHistory = { undo: [], redo: [], current: null, chars: 0 };
  const historyParts = ["profiles", "metadata", "settings", "aviso"];
  const historyControls = new WeakMap();

  function historyValue(part) {
    if (part === "profiles") return snapshotChunk({
      active: state.activeProfileId,
      records: state.profiles.map(({ id, data }) => ({ id, data })),
      alerts: state.runtime.alerts
    });
    if (part === "aviso") {
      // The style and group editors only change properties, never coordinates.
      const { styles, metadata, vsmr_groups, features } = state.aviso;
      return snapshotChunk({ styles, metadata, vsmr_groups, properties: features.map(feature => feature?.properties) });
    }
    if (part === "metadata") {
      const { last_active_profile, ...metadata } = state.metadata;
      return snapshotChunk(metadata);
    }
    return snapshotChunk(editorSettings());
  }

  function resetEditorHistory() {
    editHistory.undo.length = editHistory.redo.length = editHistory.chars = 0;
    editHistory.current = Object.fromEntries(historyParts.map(part => [part, historyValue(part)]));
    updateHistoryButtons();
  }

  function reconcileEditorHistory() {
    if (!editHistory.current || historyParts.some(part => historyValue(part) !== editHistory.current[part]))
      resetEditorHistory();
  }

  function historyLocked() {
    return !hostAuthoritativeReady || Boolean(workspaceBusyMessage()) || Boolean(pending.save) ||
      closeAfterSave || state.externalEditConflict || state.airport !== state.hostAirport ||
      state.resetProfileOverrides || state.resetAvisoOverrides;
  }

  function updateHistoryButtons() {
    for (const [direction, buttonId, title] of [
      ["undo", "#undoEdit", "Undo (Ctrl+Z)"], ["redo", "#redoEdit", "Redo (Ctrl+Y)"]
    ]) {
      const button = $(buttonId);
      const entry = editHistory[direction].at(-1);
      button.disabled = !entry || historyLocked();
      button.title = entry ? title + " — " + entry.label : title;
    }
  }

  function recordEditorChange(label, sections) {
    if (!editHistory.current) return;
    const before = {}, after = {};
    let chars = 0;
    for (const part of sections) {
      if (!historyParts.includes(part)) continue;
      const value = historyValue(part);
      const previous = editHistory.current[part];
      if (value === previous) continue;
      before[part] = previous;
      editHistory.current[part] = after[part] = value;
      chars += previous.length + value.length;
    }
    if (!chars) return;
    const { undo, redo } = editHistory;
    for (const entry of redo) editHistory.chars -= entry.chars;
    redo.length = 0;
    // Keep a drag or typing burst as one step, even across autosave acks.
    // Separate buttons and checkbox clicks are always independent.
    const active = document.activeElement;
    let control = null;
    if (active?.matches('input:not([type="checkbox"]):not([type="radio"]), textarea, [role="slider"]')) {
      // Avoid retaining detached DOM trees when an editor is rebuilt.
      if (!historyControls.has(active)) historyControls.set(active, Symbol());
      control = historyControls.get(active);
    }
    const last = undo.at(-1);
    const at = performance.now();
    if (control && last?.control === control && last.label === label && at - last.at < 850 &&
        Object.keys(last.after).join() === Object.keys(after).join()) {
      editHistory.chars -= undo.pop().chars;
      for (const part of Object.keys(before)) {
        chars += last.before[part].length - before[part].length;
        before[part] = last.before[part];
      }
      if (Object.keys(before).every(part => before[part] === after[part])) return;
    }
    undo.push({ before, after, label: String(label).slice(0, 100), at, control, chars });
    editHistory.chars += chars;
    while (undo.length > historyLimit || editHistory.chars > historyCharLimit)
      editHistory.chars -= undo.shift().chars;
  }

  function restoreHistoryPart(part, value) {
    const restored = JSON.parse(value);
    if (part === "profiles") {
      // Rebase identity on the last acknowledged save, including renames and
      // profiles that were deleted and then recreated by Undo.
      const persisted = new Map(JSON.parse(savedSnapshot.profiles).map(record => [record.id, record]));
      state.profiles = restored.records.map(({ id, data }) => {
        const previous = persisted.get(id);
        return { id, data, original: previous?.original || clone(data), persistedName: previous?.persistedName || "" };
      });
      state.activeProfileId = restored.active;
      state.metadata.last_active_profile = activeProfile().name || "";
      state.runtime.alerts = restored.alerts;
    } else if (part === "aviso") {
      const { properties, ...fields } = restored;
      Object.assign(state.aviso, fields);
      properties.forEach((props, index) => {
        const feature = state.aviso.features[index];
        if (feature && props !== null) feature.properties = props;
        else if (feature) delete feature.properties;
      });
      avisoSnapshots.delete(state.aviso);
    } else if (part === "metadata") {
      state.metadata = { ...restored, last_active_profile: activeProfile().name || "" };
    } else {
      for (const key of Object.keys(editorSettings())) delete state.settings[key];
      state.settings = { ...state.settings, ...restored };
      applyUiTheme();
    }
  }

  function stepHistory(redo = false) {
    if (historyLocked() || $("dialog[open]") || !stageFocusedEditorValue()) return;
    const from = redo ? editHistory.redo : editHistory.undo;
    const entry = from.at(-1);
    if (!entry) return;
    const expected = redo ? entry.before : entry.after;
    const values = redo ? entry.after : entry.before;
    // A runtime change (e.g. automatic visibility) must never be undone by
    // restoring unrelated editor state from an old snapshot.
    if (Object.keys(expected).some(part => historyValue(part) !== expected[part])) {
      resetEditorHistory();
      showToast("Settings changed outside this editor. History cleared.", "info");
      return;
    }
    from.pop();
    entry.control = null;
    (redo ? editHistory.undo : editHistory.redo).push(entry);
    for (const [part, value] of Object.entries(values)) restoreHistoryPart(part, value);
    Object.assign(editHistory.current, values);
    Object.keys(drafts).forEach(key => { drafts[key] = null; });
    activeTagInput = null;
    renderAll();
    updateDirtyState();
    if (state.dirty) scheduleAutosave();
    else {
      cancelAutosave();
      saveFailed = false;
      if (persistentStatusState?.origin === "save") setPersistentStatus("", "", [], "save");
    }
    showToast((redo ? "Redone" : "Undone") + " — " + entry.label);
  }
