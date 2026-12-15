#!/usr/bin/env node
"use strict";
const fs = require("fs");
const os = require("os");
const path = require("path");
const { spawnSync } = require("child_process");
const { pathToFileURL } = require("url");
const MarkdownIt = require("markdown-it");

const args = process.argv.slice(2);
if (args.length < 2) {
  console.error("usage: node render.cjs <input.md> <output.pdf> [--html <output.html>]");
  process.exit(2);
}
const inputArg = args[0];
const outputArg = args[1];
const htmlIdx = args.indexOf("--html");
const htmlOut = htmlIdx >= 0 ? args[htmlIdx + 1] : null;
const here = __dirname;
const input = path.resolve(process.cwd(), inputArg);
const output = path.resolve(process.cwd(), outputArg);
if (!fs.existsSync(input)) {
  console.error("input not found: " + input);
  process.exit(2);
}
const src = fs.readFileSync(input, "utf8");
const absIdx = src.indexOf("## 摘要");
if (absIdx < 0) {
  console.error("missing '## 摘要' in input");
  process.exit(2);
}
let body = src.slice(absIdx);
body = body.replace(/^## 目录\n[\s\S]*?(?=^## 1\. 设计总则)/m, "");
body = body.replace(/\n---\n+<!-- P-\d+ PENDING REVIEW[\s\S]*?<!-- \/P-\d+ PENDING REVIEW -->\n*/g, "\n");
const md = new MarkdownIt({ html: false, linkify: false });
const htmlBody = md.render(body);
let template = fs.readFileSync(path.join(here, "template.html"), "utf8");
const docVer = (src.match(/系统工程设计说明书[^\n]*版本 (\d+\.\d+)/) || [])[1];
const tplVer = (template.match(/<b>版本<\/b>　([\d.]+)/) || [])[1];
if (docVer && tplVer && docVer !== tplVer) {
  console.error("version mismatch: document=" + docVer + " template=" + tplVer + "; update template.html cover before rendering");
  process.exit(2);
}
if (!template.includes("@BODY@")) {
  console.error("template missing @BODY@");
  process.exit(2);
}
const html = template.replace("@BODY@", () => htmlBody);
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "lv-mps-d13-pdf-"));
const htmlPath = path.join(tmp, "d13.html");
fs.writeFileSync(htmlPath, html);
if (htmlOut) {
  const dest = path.resolve(process.cwd(), htmlOut);
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.copyFileSync(htmlPath, dest);
}
const chrome = findChrome();
if (!chrome) {
  console.error("Chrome/Chromium not found; set CHROME_PATH");
  process.exit(2);
}
fs.mkdirSync(path.dirname(output), { recursive: true });
const profile = path.join(tmp, "profile");
const chromeArgs = [
  "--headless", "--disable-gpu", "--no-first-run", "--no-default-browser-check",
  "--user-data-dir=" + profile, "--virtual-time-budget=30000", "--no-pdf-header-footer",
  "--print-to-pdf=" + output, pathToFileURL(htmlPath).href
];
const result = spawnSync(chrome, chromeArgs, { stdio: "inherit", timeout: 120000 });
if (result.error) { console.error(String(result.error)); process.exit(1); }
if (result.status !== 0) { console.error("chrome exited " + result.status); process.exit(result.status || 1); }
if (!fs.existsSync(output)) { console.error("output not produced: " + output); process.exit(1); }
console.log(JSON.stringify({ input, output, bytes: fs.statSync(output).size, version: docVer || null }));

function findChrome() {
  const env = process.env.CHROME_PATH;
  if (env && fs.existsSync(env)) return env;
  const candidates = process.platform === "win32"
    ? ["C:/Program Files/Google/Chrome/Application/chrome.exe", "C:/Program Files (x86)/Google/Chrome/Application/chrome.exe", "C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe", "C:/Program Files/Microsoft/Edge/Application/msedge.exe"]
    : process.platform === "darwin"
      ? ["/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", "/Applications/Chromium.app/Contents/MacOS/Chromium"]
      : ["/usr/bin/google-chrome", "/usr/bin/google-chrome-stable", "/usr/bin/chromium", "/usr/bin/chromium-browser"];
  for (const c of candidates) if (fs.existsSync(c)) return c;
  for (const name of ["google-chrome", "chromium", "chromium-browser", "chrome", "msedge"]) {
    const r = spawnSync(name, ["--version"], { stdio: "ignore" });
    if (!r.error && r.status === 0) return name;
  }
  return null;
}
