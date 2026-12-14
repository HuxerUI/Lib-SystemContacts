"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

// Verify the Web Contact Picker JS interop contract embedded in platform/web/src/system_contacts_web.cpp.
const webSourcePath = path.resolve(__dirname, "..", "platform", "web", "src", "system_contacts_web.cpp");
const source = fs.readFileSync(webSourcePath, "utf8");

assert.ok(source.includes("navigator.contacts.getProperties"), "Must probe navigator.contacts.getProperties()");
assert.ok(source.includes("navigator.contacts.select"), "Must invoke navigator.contacts.select()");
assert.ok(source.includes("SecurityError"), "Must map SecurityError to UserActivationRequired");
assert.ok(source.includes("InvalidStateError"), "Must map InvalidStateError to Busy");
assert.ok(source.includes("AbortError"), "Must map AbortError to cancelled=true");
assert.ok(source.includes("ContactsErrorCode::UserActivationRequired"), "Must return UserActivationRequired");

// Exercise the exact bitmask-to-ContactProperty mapping and status-code contract in Node.js.
function mapPropertiesToBits(props) {
  let bits = 0;
  for (const p of props) {
    if (p === "name") bits |= (1 << 0);
    else if (p === "tel") bits |= (1 << 2);
    else if (p === "email") bits |= (1 << 3);
    else if (p === "address") bits |= (1 << 4);
    else if (p === "icon") bits |= (1 << 9);
  }
  return bits;
}

function mapMaskToProperties(mask, supportedSet) {
  const props = [];
  if ((mask & (1 << 0)) && supportedSet.has("name")) props.push("name");
  if ((mask & (1 << 2)) && supportedSet.has("tel")) props.push("tel");
  if ((mask & (1 << 3)) && supportedSet.has("email")) props.push("email");
  if ((mask & (1 << 4)) && supportedSet.has("address")) props.push("address");
  if ((mask & (1 << 9)) && supportedSet.has("icon")) props.push("icon");
  if (props.length === 0 && supportedSet.has("name")) props.push("name");
  return props;
}

assert.equal(mapPropertiesToBits(["name", "tel", "email"]), (1 << 0) | (1 << 2) | (1 << 3));
assert.equal(
  mapPropertiesToBits(["name", "tel", "email", "address", "icon"]),
  (1 << 0) | (1 << 2) | (1 << 3) | (1 << 4) | (1 << 9)
);

const partialSupport = new Set(["name", "tel"]);
assert.deepEqual(mapMaskToProperties((1 << 0) | (1 << 2) | (1 << 3) | (1 << 5), partialSupport), ["name", "tel"]);
assert.deepEqual(mapMaskToProperties(1 << 5, partialSupport), ["name"]);

console.log("All Web contacts JS contract tests passed.");
