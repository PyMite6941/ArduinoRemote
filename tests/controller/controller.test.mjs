// Tests for docs/controller.html, the Web Bluetooth page.
//
// A real browser would talk to the ESP32 over Bluetooth. Here we load the
// page in jsdom (a browser simulator for Node) and give it a fake
// navigator.bluetooth that behaves like the firmware: it records what the
// page writes and lets the test "press a board button" by sending a
// notification. Run with:  npm test   (inside tests/controller)

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { JSDOM } from 'jsdom';

const html = readFileSync(new URL('../../docs/controller.html', import.meta.url), 'utf8');
const RX = '7f4f1235-1234-1234-1234-123456789abc';
const TX = '7f4f1236-1234-1234-1234-123456789abc';
const RN = '7f4f1237-1234-1234-1234-123456789abc';

// A pretend ESP32 running ArduinoRemote.
// pinOk: whether the person types the right PIN when the phone asks.
// Like the real firmware, every write needs a paired link: the first write
// triggers pairing, and a wrong PIN makes the write fail.
function makeFakeRemote({ name = 'ArduinoRemote', echo = true, pinOk = true } = {}) {
  const remote = { written: [], renamed: [], pinPrompts: 0, paired: false, notifyListener: null, device: null };
  const needPairing = () => {
    if (remote.paired) return;
    remote.pinPrompts++;
    if (!pinOk) throw new Error('Authentication failed');
    remote.paired = true;
  };
  const sendToPage = (char) => {
    const value = new DataView(new Uint8Array([char.charCodeAt(0)]).buffer);
    remote.notifyListener?.({ target: { value } });
  };
  const chars = {
    [RX]: {
      async writeValueWithResponse(data) {
        needPairing();
        const ch = String.fromCharCode(data[0]);
        remote.written.push(ch);
        if (echo) sendToPage(ch);   // firmware echoes every command
      },
    },
    [TX]: {
      addEventListener(type, fn) { if (type === 'characteristicvaluechanged') remote.notifyListener = fn; },
      async startNotifications() {},
    },
    [RN]: {
      async writeValue(data) { needPairing(); remote.renamed.push(new TextDecoder().decode(data)); },
    },
  };
  const listeners = {};
  const server = {
    connected: true,
    async getPrimaryService() { return { getCharacteristic: async (id) => chars[id] }; },
    disconnect() { server.connected = false; listeners.gattserverdisconnected?.(); },
  };
  remote.device = {
    name,
    addEventListener(type, fn) { listeners[type] = fn; },
    gatt: { connect: async () => server },
  };
  remote.pressBoardButton = sendToPage;            // a physical button on the board
  remote.reboot = () => server.disconnect();       // board restarts (e.g. after rename)
  remote.commands = () => remote.written.filter((c) => c !== '?');  // without the pairing ping
  return remote;
}

async function openPage(remote) {
  const dom = new JSDOM(html, {
    url: 'https://localhost/controller.html',
    runScripts: 'dangerously',
    pretendToBeVisual: true,
    beforeParse(window) {
      // Real browsers have TextEncoder; jsdom doesn't, so lend it Node's.
      window.TextEncoder = TextEncoder;
      Object.defineProperty(window.navigator, 'bluetooth', {
        value: { requestDevice: async () => remote.device },
      });
    },
  });
  const doc = dom.window.document;
  const $ = (id) => doc.getElementById(id);
  const tick = () => new Promise((r) => setTimeout(r, 0));
  return { dom, doc, $, tick, click: async (id) => { $(id).click(); for (let i = 0; i < 5; i++) await tick(); } };
}

test('buttons start disabled until connected', async () => {
  const page = await openPage(makeFakeRemote());
  assert.equal(page.$('btnForward').disabled, true);
  assert.equal(page.$('btnBack').disabled, true);
  assert.equal(page.$('status').textContent, 'Not connected');
});

test('connect enables the controls and shows the device name', async () => {
  const page = await openPage(makeFakeRemote({ name: 'Den Remote' }));
  await page.click('connect');
  assert.equal(page.$('btnForward').disabled, false);
  assert.equal(page.$('btnRename').disabled, false);
  assert.match(page.$('status').textContent, /Connected to Den Remote/);
  assert.equal(page.$('deviceName').textContent, 'Den Remote');
});

test('Forward and Back write F and B to the board', async () => {
  const remote = makeFakeRemote();
  const page = await openPage(remote);
  await page.click('connect');
  await page.click('btnForward');
  await page.click('btnBack');
  assert.deepEqual(remote.commands(), ['F', 'B']);
});

test("the board's echo is not mistaken for a board button press", async () => {
  const page = await openPage(makeFakeRemote());
  await page.click('connect');
  await page.click('btnForward');
  assert.doesNotMatch(page.$('log').textContent, /Board button/);
});

test('a physical button press on the board shows in the log and fires an event', async () => {
  const remote = makeFakeRemote();
  const page = await openPage(remote);
  await page.click('connect');
  const events = [];
  page.doc.addEventListener('arduinoremote', (e) => events.push(e.detail));
  remote.pressBoardButton('B');
  assert.match(page.$('log').textContent, /Board button: BACK/);
  assert.deepEqual(events, ['B']);
});

test('arrow keys send commands', async () => {
  const remote = makeFakeRemote();
  const page = await openPage(remote);
  await page.click('connect');
  const key = (k) => page.doc.dispatchEvent(new page.dom.window.KeyboardEvent('keydown', { key: k, bubbles: true }));
  key('ArrowRight'); key('PageUp');
  await page.tick();
  assert.deepEqual(remote.commands(), ['F', 'B']);
});

test('rename sends the new name, and a reboot asks you to reconnect', async () => {
  const remote = makeFakeRemote();
  const page = await openPage(remote);
  await page.click('connect');
  page.$('renameInput').value = 'Kitchen Remote';
  await page.click('btnRename');
  assert.deepEqual(remote.renamed, ['Kitchen Remote']);
  remote.pressBoardButton('R');            // firmware confirms
  assert.match(page.$('status').textContent, /Rename accepted/);
  remote.reboot();
  assert.match(page.$('status').textContent, /Reconnect to "Kitchen Remote"/);
  assert.equal(page.$('btnForward').disabled, true);
});

test('rename blocks names the firmware would reject', async () => {
  const remote = makeFakeRemote();
  const page = await openPage(remote);
  await page.click('connect');
  for (const bad of ['', 'x'.repeat(32), 'café']) {
    page.$('renameInput').value = bad;
    await page.click('btnRename');
  }
  assert.deepEqual(remote.renamed, []);
  assert.match(page.$('status').textContent, /1-31 printable ASCII/);
});

test('a rejected rename from the board is shown', async () => {
  const remote = makeFakeRemote();
  const page = await openPage(remote);
  await page.click('connect');
  remote.pressBoardButton('r');
  assert.match(page.$('status').textContent, /Rename rejected/);
});

test('connecting pairs first: one PIN prompt, then commands go through', async () => {
  const remote = makeFakeRemote();
  const page = await openPage(remote);
  await page.click('connect');
  assert.equal(remote.pinPrompts, 1);
  assert.deepEqual(remote.written, ['?']);       // the pairing ping
  await page.click('btnForward');
  assert.equal(remote.pinPrompts, 1);           // no second prompt
  assert.deepEqual(remote.commands(), ['F']);
});

test('a wrong PIN keeps the controls locked and says why', async () => {
  const remote = makeFakeRemote({ pinOk: false });
  const page = await openPage(remote);
  await page.click('connect');
  assert.equal(page.$('btnForward').disabled, true);
  assert.equal(page.$('btnRename').disabled, true);
  assert.match(page.$('status').textContent, /Pairing failed or cancelled/);
  assert.deepEqual(remote.written, []);
});

test('an already paired device connects with no PIN prompt', async () => {
  const remote = makeFakeRemote();
  remote.paired = true;                         // remembered from last time
  const page = await openPage(remote);
  await page.click('connect');
  assert.equal(remote.pinPrompts, 0);
  assert.equal(page.$('btnForward').disabled, false);
});
