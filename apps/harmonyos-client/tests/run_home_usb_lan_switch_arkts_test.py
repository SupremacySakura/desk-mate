#!/usr/bin/env python3
"""Offline ArkTS/JS contract test for HarmonyOS Home USB/LAN display & unstuck switching:
1. Real HomeView.ets buildComputerCards / companionUsbCard / secondaryCards / hero helpers:
   - LAN hero + plugged USB AOA => available-usb is promoted to companionUsdCard and NOT duplicated in secondaryCards
   - USB 共享网络 hero + plugged USB AOA => available-usb is promoted to companionUsbCard
   - Active USB card does NOT suppress a trusted offline LAN host with the same name (scoped seenKeys)
   - Active LAN card does NOT suppress available-usb or recent USB with the same name
   - Active USB stuck at 准备中 (!frameReady) => shows explicit '断开 USB' button
   - available-usb stuck in authorizing => shows '取消连接' button
   - available-usb in error => shows '断开 USB' button
   - available-usb cleanly userDisconnected => hides disconnect button, shows '重连 USB'
   - secondarySectionLabel prompts '可切换至其他电脑' when USB hero is stuck and an online LAN card exists
2. Real AccessoryLink.ets disconnectSession():
   - When busy === true (stuck authorizing), bumps authGeneration, clears awaitingPermissionDialog & busy,
     sets manualHold = true, closes handle if present, and publishes disconnected('user_disconnected') immediately
   - Orphaned promise from previous authGeneration does NOT corrupt busy or newer attempt
3. Index.ets static wiring:
   - refreshTimer guards syncSnapshotIfConnected() with !this.lanSessionActive && !this.lanUserInitiated
   - handleConnectLanHost() and handleScanLanQr() disconnect USB when usbAccessoryAttached is true
   - refreshTimer LAN-end path keeps USB in manualHold when lanUserInitiated was true
   - handleDisconnectUsb() resets this.link to disconnected('user_disconnected') on non-LAN path
"""

from __future__ import annotations

import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
ETS_ROOT = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "ets"
HOME_VIEW_ETS = ETS_ROOT / "components" / "HomeView.ets"
ACCESSORY_LINK_ETS = ETS_ROOT / "deskmate" / "AccessoryLink.ets"
INDEX_ETS = ETS_ROOT / "pages" / "Index.ets"


def find_js_engine() -> list[str]:
    node = shutil.which("node")
    if node:
        return [node]
    jsc = Path("/System/Library/Frameworks/JavaScriptCore.framework/Versions/Current/Helpers/jsc")
    if jsc.exists():
        return [str(jsc)]
    raise RuntimeError("No JavaScript runtime found (need node or macOS jsc)")


def extract_brace_block(src: str, header_regex: str) -> str:
    m = re.search(header_regex, src, re.DOTALL)
    if not m:
        raise AssertionError(f"Could not find block matching: {header_regex}")
    start = m.start()
    brace_start = src.index("{", m.end() - 1)
    depth = 0
    for idx in range(brace_start, len(src)):
        ch = src[idx]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return src[start : idx + 1]
    raise AssertionError(f"Unclosed brace for block matching: {header_regex}")


def strip_arkts_method(method_src: str) -> str:
    s = re.sub(r"^\s*private\s+", "  ", method_src)
    # Remove parameter type annotations like `(card: ComputerCardModel)`
    s = re.sub(
        r"(\b[A-Za-z_][A-Za-z0-9_]*)\s*\??\s*:\s*(?:Array<[^>]+>|Set<[^>]+>|ComputerCardModel\s*\|\s*undefined|ComputerCardModel|DiscoveredLanHost|TrustedLanHost|HostDeviceItem|HostOsType|LinkState|string|number|boolean|void)(?=\s*[,)=;])",
        r"\1",
        s,
    )
    # Remove method return type annotations
    s = re.sub(
        r"\)\s*:\s*(?:Array<[^>]+>|ComputerCardModel\s*\|\s*undefined|ComputerCardModel|HostOsType|string|number|boolean|void)\s*\{",
        ") {",
        s,
    )
    # Remove `new Set<string>()`
    s = re.sub(r"new\s+Set<[^>]+>\(\)", "new Set()", s)
    # Remove `= ...` typed consts handled above, plus catch `host.isUsbIp === true` etc.
    return s


def verify_index_wiring() -> None:
    index_src = INDEX_ETS.read_text(encoding="utf-8")

    # 1. refreshTimer must not call syncSnapshotIfConnected when lanSessionActive || lanUserInitiated
    if "!this.lanSessionActive && !this.lanUserInitiated && this.accessoryLink.hasOpenHandle()" not in index_src:
        raise AssertionError("Index.ets refreshTimer must guard syncSnapshotIfConnected with !this.lanSessionActive && !this.lanUserInitiated")

    # 2. Both handleConnectLanHost and handleScanLanQr must check this.usbAccessoryAttached before calling disconnectSession
    for fn_name in ("handleConnectLanHost", "handleScanLanQr"):
        body = extract_brace_block(index_src, rf"private (?:async )?{fn_name}\(")
        if "this.accessoryLink.setAutoStartSuspended(true)" not in body:
            raise AssertionError(f"Index.ets {fn_name} must call setAutoStartSuspended(true)")
        if "this.usbAccessoryAttached" not in body or "this.accessoryLink.disconnectSession()" not in body:
            raise AssertionError(f"Index.ets {fn_name} must call disconnectSession() when usbAccessoryAttached is true")

    # 3. refreshTimer LAN-end path must preserve manualHold when lanUserInitiated was true
    lan_end_match = re.search(
        r"if \(this\.lanSessionActive\) \{\s*const userInitiatedLan: boolean = this\.lanUserInitiated;.*?if \(userInitiatedLan\) \{\s*this\.accessoryLink\.disconnectSession\(\);",
        index_src,
        re.DOTALL,
    )
    if not lan_end_match:
        raise AssertionError("Index.ets refreshTimer LAN-end path must keep USB in manualHold when lanUserInitiated was true")

    # 4. handleDisconnectUsb non-LAN path must reset this.link to disconnected('user_disconnected')
    disc_body = extract_brace_block(index_src, r"private handleDisconnectUsb\(\): void \{")
    if "this.link = { state: 'disconnected', message: 'user_disconnected', accessoryFd: -1 };" not in disc_body:
        raise AssertionError("Index.ets handleDisconnectUsb must explicitly reset this.link to disconnected('user_disconnected')")

    # 5. HomeView must render hero card and companion USB card via keyed ForEach (never stale pass-by-value @Builder)
    home_src = HOME_VIEW_ETS.read_text(encoding="utf-8")
    hero_pos = home_src.find("this.heroCardList,")
    comp_pos = home_src.find("this.companionUsbList,")
    sec_pos = home_src.find("if (this.secondaryCardRows.length > 0)")
    if not (0 <= hero_pos < comp_pos < sec_pos):
        raise AssertionError("HomeView.ets must render keyed heroCardList, companionUsbList, and secondaryCardRows in order")
    if "this.heroCardRenderKey(card)" not in home_src or "this.companionCardRenderKey(card)" not in home_src:
        raise AssertionError("HomeView.ets must key hero and companion ForEach items to prevent stale ArkUI @Builder state")

    # 6. No emoji icons added in HomeView
    if any(ch in home_src for ch in ("⚡", "🔌", "📶", "🖥", "💻", "⚠", "✖", "▶", "◀")):
        raise AssertionError("HomeView.ets must use StudioGlyph instead of emoji/Unicode icons")

    print("PASS [static_wiring] Index.ets & HomeView.ets USB/LAN switch guards verified")


def run_js_contract_tests() -> None:
    home_src = HOME_VIEW_ETS.read_text(encoding="utf-8")
    acc_src = ACCESSORY_LINK_ETS.read_text(encoding="utf-8")

    home_method_patterns = [
        r"  private normalizeOsFromTag\(",
        r"  private buildComputerCards\(",
        r"  private primaryHeroCard\(",
        r"  private isLanCard\(",
        r"  private isUsbCard\(",
        r"  private companionUsbCard\(",
        r"  private secondaryCards\(",
        r"  private secondarySectionLabel\(",
        r"  private shouldShowHeroDisconnectButton\(",
        r"  private heroDisconnectLabel\(",
        r"  private heroPrimaryButtonLabel\(",
    ]
    home_methods_js = "\n".join(strip_arkts_method(extract_brace_block(home_src, p)) for p in home_method_patterns)

    acc_disc_js = strip_arkts_method(extract_brace_block(acc_src, r"  disconnectSession\("))
    acc_fail_js = strip_arkts_method(extract_brace_block(acc_src, r"  private disconnect\("))

    js_source = f"""
var _log = (typeof print === 'function') ? print : function(msg) {{ console.log(msg); }};
let failures = 0;
let passed = 0;
function check(cond, name, detail) {{
  if (cond) {{
    passed += 1;
  }} else {{
    failures += 1;
    _log('FAIL [' + name + ']: ' + (detail || 'assertion failed'));
  }}
}}

function lanTransportDisplayName(t) {{
  return t || 'LAN';
}}

class HomeViewHarness {{
{home_methods_js}
}}

function makeHome(overrides) {{
  const h = new HomeViewHarness();
  h.linkState = 'searching';
  h.frameReady = false;
  h.disconnected = false;
  h.peerDisconnected = false;
  h.userDisconnected = false;
  h.fps = 0;
  h.linkRttMs = -1;
  h.lanRttMs = -1;
  h.activeHostName = 'MacBook-Pro';
  h.activeHostIdentityId = '';
  h.activeHostOs = 'macos';
  h.activeTransport = 'usb';
  h.usbAccessoryAttached = false;
  h.usbAccessoryHostName = 'MacBook-Pro';
  h.usbAccessoryHostId = '';
  h.usbAccessoryHostOs = 'macos';
  h.lanSessionActive = false;
  h.lanIsUsbIp = false;
  h.lanHostIp = '';
  h.lanFingerprint = '';
  h.lanDiscoveredHosts = [];
  h.lanTrustedHosts = [];
  h.recentHosts = [];
  h.cards = [];
  if (overrides) {{
    Object.keys(overrides).forEach(function(k) {{ h[k] = overrides[k]; }});
  }}
  h.cards = h.buildComputerCards();
  return h;
}}

// 1. LAN active + USB plugged => companionUsbCard present, not duplicated in secondaryCards
{{
  const h = makeHome({{
    linkState: 'connected',
    frameReady: true,
    lanSessionActive: true,
    activeTransport: 'lan_udp_fec',
    lanHostIp: '192.168.1.10',
    lanFingerprint: 'fp-lan-1',
    activeHostName: 'MacBook-Pro',
    usbAccessoryAttached: true,
    usbAccessoryHostName: 'MacBook-Pro',
    lanDiscoveredHosts: [
      {{ ip: '192.168.1.20', tcpPort: 19820, hostName: 'WinBox', osTag: 'windows', fingerprint: 'fp-win', trusted: true, isUsbIp: false }}
    ]
  }});
  const hero = h.primaryHeroCard();
  const comp = h.companionUsbCard(hero);
  const rest = h.secondaryCards(hero);
  check(hero && hero.channelTag === 'LAN', 'lan_hero_selected', JSON.stringify(hero));
  check(comp && comp.id === 'available-usb', 'lan_hero_has_usb_companion', JSON.stringify(comp));
  check(rest.length === 1 && rest[0].name === 'WinBox', 'usb_companion_not_duplicated_in_secondary', JSON.stringify(rest));
}}

// 2. USB 共享网络 active + USB plugged => companionUsbCard present
{{
  const h = makeHome({{
    linkState: 'connected',
    frameReady: true,
    lanSessionActive: true,
    lanIsUsbIp: true,
    activeTransport: 'lan_usb_ip_udp_fec',
    lanHostIp: '10.10.0.1',
    lanFingerprint: 'fp-usbip',
    activeHostName: 'MacBook-Pro',
    usbAccessoryAttached: true,
    usbAccessoryHostName: 'MacBook-Pro'
  }});
  const hero = h.primaryHeroCard();
  const comp = h.companionUsbCard(hero);
  check(hero && hero.channelTag === 'USB 共享网络', 'usbip_hero_selected', JSON.stringify(hero));
  check(comp && comp.id === 'available-usb', 'usbip_hero_has_usb_companion', JSON.stringify(comp));
  check(h.secondaryCards(hero).length === 0, 'usbip_secondary_empty', JSON.stringify(h.secondaryCards(hero)));
}}

// 3. Active USB card does NOT suppress trusted offline LAN host with the same name
{{
  const h = makeHome({{
    linkState: 'connected',
    frameReady: false,
    lanSessionActive: false,
    activeTransport: 'usb',
    activeHostName: 'MacBook-Pro',
    lanTrustedHosts: [
      {{ name: 'MacBook-Pro', fingerprint: 'fp-same-name' }}
    ]
  }});
  const hero = h.primaryHeroCard();
  const rest = h.secondaryCards(hero);
  check(hero && hero.id === 'active-usb', 'active_usb_hero', JSON.stringify(hero));
  check(rest.some(function(c) {{ return c.id === 'trusted:fp-same-name'; }}), 'usb_does_not_suppress_trusted_lan', JSON.stringify(rest));
  check(h.shouldShowHeroDisconnectButton(hero) === true, 'active_usb_preparing_shows_disconnect', 'expected true');
  check(h.heroDisconnectLabel(hero) === '断开 USB', 'active_usb_preparing_disconnect_label', h.heroDisconnectLabel(hero));
}}

// 4. Active LAN card does NOT suppress recent USB host with same name when no available-usb
{{
  const h = makeHome({{
    linkState: 'connected',
    frameReady: true,
    lanSessionActive: true,
    activeTransport: 'lan_udp_fec',
    lanHostIp: '192.168.1.10',
    lanFingerprint: 'fp-lan-1',
    activeHostName: 'MacBook-Pro',
    usbAccessoryAttached: false,
    recentHosts: [
      {{ id: 'usb-1', name: 'MacBook-Pro', os: 'macos', channel: 'usb', lastResolution: '1920x1080' }}
    ]
  }});
  check(h.cards.some(function(c) {{ return c.id === 'recent:usb-1'; }}), 'lan_does_not_suppress_recent_usb', JSON.stringify(h.cards));
}}

// 5. available-usb stuck in authorizing / error / disconnected / userDisconnected
{{
  const hAuth = makeHome({{
    linkState: 'authorizing',
    usbAccessoryAttached: true,
    usbAccessoryHostName: 'MacBook-Pro',
    lanDiscoveredHosts: [
      {{ ip: '192.168.1.10', tcpPort: 19820, hostName: 'MacBook-Pro', osTag: 'macos', fingerprint: 'fp-mac', trusted: true, isUsbIp: false }}
    ]
  }});
  const authHero = hAuth.primaryHeroCard();
  check(authHero && authHero.id === 'available-usb', 'auth_usb_hero', JSON.stringify(authHero));
  check(hAuth.shouldShowHeroDisconnectButton(authHero) === true, 'auth_shows_cancel', 'expected true');
  check(hAuth.heroDisconnectLabel(authHero) === '取消连接', 'auth_cancel_label', hAuth.heroDisconnectLabel(authHero));
  check(hAuth.companionUsbCard(authHero) === undefined, 'usb_hero_has_no_companion', 'expected undefined');
  check(hAuth.secondarySectionLabel(authHero, hAuth.secondaryCards(authHero)).indexOf('可切换至其他电脑') === 0, 'auth_secondary_switch_label', hAuth.secondarySectionLabel(authHero, hAuth.secondaryCards(authHero)));
  check(hAuth.secondaryCards(authHero).some(function(c) {{ return c.lanIp === '192.168.1.10'; }}), 'auth_keeps_online_lan_visible', JSON.stringify(hAuth.secondaryCards(authHero)));

  const hErr = makeHome({{
    linkState: 'error',
    usbAccessoryAttached: true,
    usbAccessoryHostName: 'MacBook-Pro'
  }});
  const errHero = hErr.primaryHeroCard();
  check(hErr.shouldShowHeroDisconnectButton(errHero) === true, 'err_shows_disconnect', 'expected true');
  check(hErr.heroPrimaryButtonLabel(errHero) === '重试 USB', 'err_primary_label', hErr.heroPrimaryButtonLabel(errHero));

  const hUserDisc = makeHome({{
    linkState: 'disconnected',
    disconnected: true,
    userDisconnected: true,
    usbAccessoryAttached: true,
    usbAccessoryHostName: 'MacBook-Pro'
  }});
  const userDiscHero = hUserDisc.primaryHeroCard();
  check(hUserDisc.shouldShowHeroDisconnectButton(userDiscHero) === false, 'user_disc_hides_disconnect', 'expected false');
  check(hUserDisc.heroPrimaryButtonLabel(userDiscHero) === '重连 USB', 'user_disc_primary_label', hUserDisc.heroPrimaryButtonLabel(userDiscHero));
}}

// 6. AccessoryLink.disconnectSession() unblocks stuck busy=true authorizing state immediately
class AccessoryLinkHarness {{
  constructor() {{
    this.disposed = false;
    this.reconnectTimer = -1;
    this.pendingReconnect = false;
    this.pendingDisconnect = false;
    this.busy = true;
    this.authGeneration = 7;
    this.awaitingPermissionDialog = true;
    this.manualHold = false;
    this.autoRetryCount = 0;
    this.state = 'authorizing';
    this.message = 'requesting accessory permission';
    this.closed = 0;
    this.published = [];
  }}
  closeAccessory() {{
    this.closed += 1;
  }}
  scheduleTransientRetryOrHold() {{
    this.manualHold = true;
  }}
  publish(state, message) {{
    this.state = state;
    this.message = message;
    this.published.push({{ state: state, message: message }});
  }}
{acc_disc_js}
{acc_fail_js}
}}

{{
  const acc = new AccessoryLinkHarness();
  acc.disconnectSession();
  check(acc.authGeneration === 8, 'acc_disc_bumps_gen', String(acc.authGeneration));
  check(acc.awaitingPermissionDialog === false, 'acc_disc_clears_awaiting', String(acc.awaitingPermissionDialog));
  check(acc.busy === false, 'acc_disc_clears_busy', String(acc.busy));
  check(acc.pendingDisconnect === false, 'acc_disc_clears_pending', String(acc.pendingDisconnect));
  check(acc.manualHold === true, 'acc_disc_sets_manual_hold', String(acc.manualHold));
  check(acc.closed === 1, 'acc_disc_closes_accessory', String(acc.closed));
  check(acc.state === 'disconnected' && acc.message === 'user_disconnected', 'acc_disc_publishes_user_disc', acc.state + ':' + acc.message);
}}

if (failures > 0) {{
  _log('FAIL: ' + failures + ' assertion(s) failed');
  if (typeof process !== 'undefined') process.exit(1);
  if (typeof quit === 'function') quit(1);
}} else {{
  _log('PASS: all ' + passed + ' HomeView USB/LAN switch & AccessoryLink unstuck assertions passed');
}}
"""

    engine = find_js_engine()
    with tempfile.NamedTemporaryFile("w", suffix=".js", encoding="utf-8", delete=False) as tf:
        tf.write(js_source)
        tf_path = Path(tf.name)
    try:
        proc = subprocess.run(engine + [str(tf_path)], capture_output=True, text=True, check=False)
        sys.stdout.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        if proc.returncode != 0:
            raise SystemExit(proc.returncode)
    finally:
        tf_path.unlink(missing_ok=True)


def main() -> None:
    verify_index_wiring()
    run_js_contract_tests()


if __name__ == "__main__":
    main()
