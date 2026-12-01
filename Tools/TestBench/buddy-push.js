// Push to Unreal from the command line: runs BuddyLab.html's own buildConfig() (its defaults, every
// step switched on unless named with --off) and sends it to PushStateTreeConfig over Remote Control,
// exactly as the page's button does. Prints the editor's report.
//   node buddy-push.js                 all steps on, default values
//   node buddy-push.js --off aside     step "aside" switched off
//   node buddy-push.js --print         only print the configuration
const fs = require("fs");
const path = require("path");

const html = fs.readFileSync(path.join(__dirname, "..", "BuddyLab.html"), "utf8").split("\n");
const src = html.slice(html.findIndex(l => l.trim() === "<script>") + 1, html.findIndex(l => l.trim() === "</script>")).join("\n");

// Just enough of a browser for the page's script to load without drawing anything.
const element = () => ({ width: 1400, height: 1000, style: {}, checked: true, value: "300", textContent: "", innerHTML: "",
  className: "", dataset: {}, classList: { toggle() {} }, setAttribute() {}, appendChild() {},
  addEventListener() {}, querySelector: () => element(), getContext: () => new Proxy({}, { get: () => () => {}, set: () => true }),
  getBoundingClientRect: () => ({ left: 0, top: 0, width: 1400, height: 1000 }) });
global.document = { getElementById: element, createElement: element, documentElement: { dataset: {} } };
global.getComputedStyle = () => ({ getPropertyValue: () => "" });
global.matchMedia = () => ({ matches: false });
global.addEventListener = () => {};
global.requestAnimationFrame = () => 0;
global.localStorage = { getItem: () => null, setItem: () => {} };
global.navigator = { clipboard: { writeText: async () => {} } };

const lab = new Function(src + ";return { buildConfig, ON, P };")();
const args = process.argv.slice(2);
for (let i = 0; i < args.length; i++) if (args[i] === "--off") lab.ON[args[++i]] = false;
const config = lab.buildConfig();

if (args.includes("--print")) {
  console.log(JSON.stringify(config, null, 2));
} else {
  fetch("http://127.0.0.1:30010/remote/object/call", {
    method: "PUT", headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ objectPath: "/Script/Multiplayer_GASEditor.Default__ViperStateTreeEditLibrary",
      functionName: "PushStateTreeConfig", parameters: { ConfigJson: JSON.stringify(config) } }),
  }).then(r => r.text()).then(t => { try { console.log(JSON.parse(t).ReturnValue); } catch (e) { console.log(t); } })
    .catch(() => { console.log("No editor answered on 127.0.0.1:30010 (WebControl.StartServer?)"); process.exitCode = 1; });
}
