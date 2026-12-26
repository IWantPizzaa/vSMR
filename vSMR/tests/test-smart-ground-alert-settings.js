"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const model = fs.readFileSync(path.join(__dirname, "../src/control_center/web/app-model.js"), "utf8");
const alertTypes = vm.runInNewContext(model + "\nALERT_TYPES", {
  window: {}, document: { documentElement: { classList: { toggle() {} } } }
});
const controls = Array.from(alertTypes, alertType => ({
  checked: alertType !== "NO TAXI", dataset: { alertType }
}));
const control = type => controls.find(input => input.dataset.alertType === type);
const context = vm.createContext({
  state: { activeProfileId: "profile-1" },
  drafts: { alerts: { profileId: "profile-1", data: {
    visibility: "normal", runways: [], rimcas: { inactive_alerts: ["NO TAXI", "FUTURE ALERT"], timer: [60, 45, 30, 15, 0], timer_lvp: [120, 90, 60, 30, 0] }
  } } },
  clone: value => structuredClone(value),
  $: () => null,
  $$: selector => selector === "[data-alert-type]" ? controls : []
});
vm.runInContext(fs.readFileSync(path.join(__dirname, "../src/control_center/web/app-settings.js"), "utf8"), context);
control("SG COLLISION").checked = false;
let result = context.captureAlertsDraft();
assert.deepEqual(new Set(Array.from(result.rimcas.inactive_alerts)), new Set(["FUTURE ALERT", "NO TAXI", "SG COLLISION"]));
control("SG COLLISION").checked = true; control("OFF TRACK").checked = false;
result = context.captureAlertsDraft();
assert.deepEqual(new Set(Array.from(result.rimcas.inactive_alerts)), new Set(["FUTURE ALERT", "NO TAXI", "OFF TRACK"]));
control("OFF TRACK").checked = true; control("STOP PASSED").checked = false;
result = context.captureAlertsDraft();
assert.deepEqual(new Set(Array.from(result.rimcas.inactive_alerts)), new Set(["FUTURE ALERT", "NO TAXI", "STOP PASSED"]));
assert.equal(result.visibility, "normal");
assert.deepEqual(Array.from(result.rimcas.timer), [60, 45, 30, 15, 0]);
console.log("Smart Ground alert settings: independent switches, existing RIMCAS and unlisted IDs preserved.");
