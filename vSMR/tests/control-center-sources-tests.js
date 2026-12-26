"use strict";

async function runSourcesTests(api, expect, { initial, outbound, waitFor }) {
  const clean = structuredClone(initial);
  clean.airport = "LFPG";
  clean.reason = "reload";
  clean.activeProfile = clean.profiles[0]?.name || "Default";
  clean.configRevision = "settings-one";
  clean.avisoRevision = "map-one";
  clean.settings.dataHealth = { profilesHealthy: true, avisoHealthy: true };
  const path = 'Maps/<img id="aviso-source-injected">/LFPG.geojson';
  clean.settings.avisoSource = {
    airport: "LFPG", mode: "manual", activePath: path, origin: "local", selected: true,
    hasCache: true, hasBundle: true, hasManual: true, manualPath: path, snapshot: "1abcde23",
    otherAirports: { LFMN: "auto" }
  };
  const send = (payload, id) => api.receive({ version: 1, id, type: "state.authoritative", payload });
  const button = () => document.querySelector("#avisoSourcesButton");
  const dialog = () => document.querySelector("#avisoSourcesDialog");
  const option = key => dialog()?.querySelector('[data-source-mode="' + key + '"]');
  const start = outbound.length;
  send(clean, "source-fixture");
  api.open("settings");
  expect(!!button(), "Settings exposes the AVISO source manager");
  if (!button()) return;
  button().click();
  expect(dialog()?.open && dialog().textContent.includes("LFPG") && dialog().textContent.includes("LFMN"),
    "Manager identifies the current airport and other open screens");
  expect(dialog()?.textContent.includes(path) && !document.querySelector("#aviso-source-injected"),
    "The native source path is displayed as literal text");
  expect(option("manual")?.disabled && !option("auto")?.disabled && !option("bundled")?.disabled,
    "The active file is marked while automatic and bundled maps remain selectable");
  option("auto")?.click();
  const automatic = outbound.slice(start).find(message => message.type === "aviso.source");
  expect(automatic?.payload?.mode === "auto" && automatic.payload.airport === "LFPG" &&
    automatic.payload.configRevision === "settings-one" && automatic.payload.avisoRevision === "map-one" &&
    !Object.hasOwn(automatic.payload, "path"), "Automatic mode is scoped to the current revision and ICAO without sending a file path");
  dialog()?.close();
  const cached = structuredClone(clean);
  cached.avisoRevision = "map-two";
  Object.assign(cached.settings.avisoSource, {
    mode: "auto", origin: "cache", activePath: "Cache/LFPG.geojson"
  });
  send(cached, automatic?.id || "auto-fixture");
  button().click();
  expect(option("auto")?.disabled && !option("manual")?.disabled &&
    dialog()?.textContent.includes("1abcde23"), "Automatic mode keeps the personal file and identifies the cached snapshot");
  option("manual")?.click();
  const reactivate = outbound.slice(start).find(entry => entry.type === "aviso.source" && entry.payload.mode === "manual");
  expect(reactivate?.payload?.avisoRevision === "map-two", "Restoring the personal map targets the latest map revision");
  if (reactivate) api.receive({ version: 1, id: reactivate.id, type: "state.error", payload: { message: "Invalid map" } });
  dialog()?.close();
  button().click();
  expect(option("auto")?.disabled, "Failed activation leaves the previous selection in place");
  const changed = structuredClone(cached);
  changed.airport = "LFMN";
  changed.settings.avisoSource.airport = "LFMN";
  changed.settings.avisoSource.hasManual = false;
  send(changed, "new-airport");
  const pendingCount = outbound.filter(entry => entry.type === "aviso.source").length;
  option("bundled")?.click();
  expect(outbound.filter(entry => entry.type === "aviso.source").length === pendingCount,
    "Switching ICAO invalidates the previously opened source chooser");
  dialog()?.close();
  button().click();
  expect(option("manual")?.disabled, "A missing personal file cannot be activated");
  dialog()?.querySelector('[data-source-import="github"]')?.click();
  expect(document.querySelector("#resourceGithubDialog")?.open &&
    document.querySelector("#resourceGithubTitle")?.textContent.includes("AVISO"),
    "GitHub uses the native AVISO download workflow");
  document.querySelector("#resourceGithubDialog")?.close();
  dialog()?.close();
  expect(!outbound.slice(start).some(message => message.type === "state.save"),
    "Source selection never saves the editor document or rewrites personal maps");
  send(clean, "source-end");
  await waitFor(() => !document.querySelector("#reloadButton")?.disabled, "Source switches leave no pending commands");
}
