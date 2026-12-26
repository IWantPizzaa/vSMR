"use strict";

async function runHistoryTests(api, expect, { initial, outbound, waitFor }) {
  const find = selector => document.querySelector(selector);
  const sendKey = (target, key, ctrlKey = false) => target.dispatchEvent(
    new KeyboardEvent("keydown", { key, ctrlKey, bubbles: true, cancelable: true }));
  const restore = (airport = initial.airport, reason = "reload") => api.receive({
    version: 1, type: "state.authoritative", payload: { ...structuredClone(initial), airport, reason }
  });
  const waitSave = async start => {
    await waitFor(() => outbound.slice(start).some(message => message.type === "state.save"),
      "History changes pass through autosave");
    await waitFor(() => !find("#reloadButton").disabled, "History autosave was acknowledged");
    return outbound.slice(start).find(message => message.type === "state.save")?.payload;
  };
  restore();
  api.open("settings");
  const search = find("#settingSearch");
  const findSetting = query => {
    sendKey(document.body, "f", true);
    expect(document.activeElement === search, "Ctrl+F focuses the settings search");
    search.value = query;
    search.dispatchEvent(new Event("input", { bubbles: true }));
    sendKey(search, "Enter");
  };
  const initialCount = outbound.length;
  findSetting("tag font size");
  expect(document.activeElement === find("#tagLabelFontSize") &&
    Boolean(find('[data-profile-panel="tags"].active')), "Search opens the correct tab and focuses the field");
  expect(sendKey(find("#tagLabelFontSize"), "z", true), "Native text undo remains available");
  findSetting("test timer sound");
  expect(document.activeElement === find('[data-action="test-timer-audio"]') &&
    !outbound.slice(initialCount).some(m => m.type === "audio.test"), "Search never invokes a result action");

  const toggle = find("#settingsShowNorthIndicator");
  const original = toggle.checked;
  let start = outbound.length;
  toggle.click();
  const saved = await waitSave(start);
  expect(saved?.settings?.showNorthIndicator !== original && !saved?.aviso, "Settings history does not save geometry");
  start = outbound.length;
  sendKey(document.body, "z", true);
  expect(toggle.checked === original && !find("#redoEdit").disabled, "Ctrl+Z undoes a saved setting");
  const undone = await waitSave(start);
  expect(undone?.settings?.showNorthIndicator === original && !undone?.aviso, "Undo persists through the regular save path");
  sendKey(document.body, "y", true);
  expect(toggle.checked !== original, "Ctrl+Y reapplies the setting");
  find("#undoEdit").click();
  find("#settingsRdfEnabled").click();
  expect(find("#redoEdit").disabled, "A new edit clears the redo branch");

  api.open("groups");
  if (initial.aviso.vsmr_groups?.length) {
    const name = find("#avisoGroupName");
    const previous = name.value;
    for (const value of ["A", "AB", "ABC"]) {
      name.focus();
      name.value = value;
      name.dispatchEvent(new Event("input", { bubbles: true }));
    }
    name.blur();
    find("#undoEdit").click();
    expect(name.value === previous, "One click undoes a typing burst in an AVISO group");
    find("#redoEdit").click();
    expect(name.value === "ABC", "Redo restores the AVISO group");
  }
  restore();
  expect(find("#undoEdit").disabled && find("#redoEdit").disabled, "Restore clears history");
  api.open("settings");
  find("#settingsShowNorthIndicator").click();
  start = outbound.length;
  await waitSave(start);
  restore("ZZZZ", "update");
  expect(find("#undoEdit").disabled && find("#redoEdit").disabled, "Changing airport clears history");
  restore();
  api.open("profiles");
  const name = find("#profileName");
  const originalName = name.value;
  name.value = "History profile";
  name.dispatchEvent(new Event("input", { bubbles: true }));
  name.blur();
  start = outbound.length;
  await waitSave(start);
  start = outbound.length;
  find("#undoEdit").click();
  const rename = await waitSave(start);
  expect(name.value === originalName && rename?.profileIdentities?.some(profile =>
    profile.currentName === originalName && profile.persistedName === "History profile"),
    "Undo of a saved profile rename keeps the persisted identity");
  api.receive({ version: 1, type: "state.authoritative", payload: { ...structuredClone(initial), reason: "profile" } });
  expect(find("#undoEdit").disabled && find("#redoEdit").disabled, "A host profile switch starts fresh history");
  restore();
  api.open("settings");
  find("#settingsShowNorthIndicator").click();
  start = outbound.length;
  await waitSave(start);
  const imported = structuredClone(initial.profiles);
  imported.find(record => record.name).name = "Imported profile";
  start = outbound.length;
  api.receive({ version: 1, type: "resource.loaded", payload: {
    resource: "profiles", data: imported, source: "computer", path: "import.json"
  } });
  await waitSave(start);
  expect(find("#undoEdit").disabled && find("#redoEdit").disabled, "An import clears previous editor history");
  restore();
  api.open("settings");
}
