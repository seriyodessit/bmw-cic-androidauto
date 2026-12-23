# HUD over MOST: static RE of the CIC dump (01.12.2026, rc2 additions in §7)

Source: the car's own `CicHighEceUsaSecond` (not included) (CIC 4.6.11, sha256 e95ac34d…,
non-PIC SH4 exec, text VA = 0x08040000 + file offset, stripped: 1584 dynsyms only) and
the car's own `HmiMain` B1003-500-0947B (not included; named dynsyms). Static only, no car.
Tools: a private SH4 disassembler (not included), string xrefs by absolute literal.
**[P]** proven with address, **[L]** likely (strong circumstantial), **[G]** guess.

## 1. Result
- HUD guidance is drawn by `CPRgsHUDRenderer` in CicHighEceUsaSecond through a generated HB proxy of
  the FBlock **HUD_Terminal = 0x82** (vector/text terminal on the HUD). Function ids 0x200..0x247,
  0x300, 0xC00, 0xC01 are proven; names for 7 of them are proven/likely (table 3).
- The **payload byte layout is NOT proven**: parameters are filled by generic HB setters per
  "session" slot and serialised by framework code that was not traced.
- **No proven send path from HmiMain/libcicaa.** HmiMain's MOST traffic goes over QNX messages to the
  MTP router inside CicHighEceUsaSecond (`GMTP::CGMTPQNXChannelClient`, `MtpHmi.HBMOSTDevice`); HmiMain
  only has a `CPxyHUD_Terminal` proxy with one function (`CHUDSelection`). No generic "send raw
  telegram" entry point was located with confidence.
- → per the rule "do not invent a writer": hud-draw rc1 is a **dry run** (logs the frames and the
  operations a writer would send). Superseded: the working sender is described in docs/HUD-0947B.md.

## 2. FBlock / instance
| item | value | evidence |
|---|---|---|
| HUD_Terminal FBlock ID | **0x82** [P] | CicHigh `getFBlockID` 0x0891140c returns `mov.w 0x82`; HmiMain `CPxyHUD_Terminal` ctor 0x08a47318 passes `0x82` to the CPxyBase ctor exactly where `CPxyConnectionMaster` passes 3 (0x08920498) and `CPxyVehicle` 5. |
| Instance | "Kombi" instance, value not proven [G: 0x00 or 0x01] | HmiMain `CPxyHUD_Terminal::m_FactoryInstID_Kombi` 0x08dcd3dc initialised at 0x08a47732 with (FACTORY, 0, 0x82, 0, 1). |
| Proxy object (CicHigh) | vtable 0x09918fb8, ctor 0x08911420.., dtor 0x08911044 [P] | 25 function objects at +0x6c..+0x3740 |
| HmiMain proxy | `CPxyHUD_Terminal` (vtable 0x08d3a18c), only `CHUDSelection` (vtable 0x08d3a130) [P] | `CStHUDController::onHUDSelection` 0x084cb954 |
| Other HUD FBlock | `CPxyHUDInterface` (CControlHUD/CStatusHUD/…HUD2/KOMBI) = brightness/height/settings, not guidance [P names] | |

## 3. HUD_Terminal function ids (CicHigh)
FktID = halfword at function object +24, set in each function ctor (`mov.w lit,@(24,obj)`), read by
0x08114858 [P]. Getter = `proxy + offset`.

| FktID | getter / obj off | name | evidence |
|---|---|---|---|
| 0x200 | 0x08910e50 / +0x6c | **CreateInstance** [P] | `createHUDInstancesForNavi` 0x088f573c: per session 1..N `clear(s)`, `set(s,type)`, `set(s,parent)`, `setString(s,"TopFrame"/"GuideIcon"/…)`, `sendAck(s)`; failure log `mHUDTerminal.getCreateInstance().sendAck(TOPFRAME_SESSION_ID) failed!` |
| 0x201 | +0x2f4 | ? | |
| 0x203 | 0x08910e76 / +0x54c | reset/destroy-all before create [G] | called with session 0 right before the CreateInstance series |
| 0x204 | +0x75c | **SetVisibility** [L] | only user near `setVisibilityTopFrame %d` (0x088f3324) and in the maneuver re-set path |
| 0x205, 0x20e, 0x211, 0x215, 0x218, 0x219, 0x21c, 0x21f, 0x220, 0x247, 0x300, 0xC00 | | ? (SwitchVisibility, PotentiometerSetValue, … among them) | |
| 0x210 | +0xdcc | **TextareaSetText** [L] | `set turnToStreet to: %s`, `HUD not initialised` |
| 0x21b | +0x196c | fill colour [L] | ` fill-color %u on instance %u` |
| 0x21d | +0x1dbc | **ImageAddPolygon** [L] | `MOST: instance=%u, noPoints=%u` (0x08905e00..): 4 params set by 0x0890d8e0 (u16 instance), 0x0890d954 (32-bit), 0x0890d9c8 (u8), 0x0890da3c (array/ptr) [G types] |
| 0x21e | +0x2058 | **drawVectorCircle** (x,y,r,start,end,lineWidth) [L] | `CPRgsHUDRenderer::drawVectorCircle(...)` 0x088f43a4 |
| 0x226 / 0x229 | +0x2760 / +0x2bdc | bargraph attributes [L] | `setBargraphAttributes` |
| 0x22b | +0x2e94 | **FrameAddItem** [L] | `added comingStreet`, `added Distance`, `added Bargraph`, `added Unit` |
| 0xC01 | +0x3740 | **HUDSelection** (what the driver selected for the HUD) [L] | ` ->HUDSelection=%d` |

Named instances created by the CIC (strings 0x09914764..): TopFrame, GuideIcon, GuideIcon2,
1./2.GuidingIcon, 1./2.DecreasingArrow, 1./2.LaneGuidance, ComingStreet, Distance, Unit, Potentiometer,
Bargraph. Error counters name the ops: CreateInstance, SetVisibility, SwitchVisibility,
TextareaSetText, ImageAddPolygon, PotentiometerSetValue, FrameAddItem (0x09914878) [P strings].
Path ops `MOVE_TO`, `LINE_TO` (0x099138e8) [P]. **No speed-limit element on HUD_Terminal**: speed-limit
code (`drawSpeedLimit`, `speedLimitBitmap%d`) belongs to the map viewer / ADAS [P strings].

## 4. Guidance active / idle
- CicHigh: renderer logs `REASON_CONNECTED (HUD)` / `REASON_DISCONNECTED (HUD)`, `initHUDForNavi
  HudTermInitialized %d` (instances are created when the HUD log-device connects, not per route) [P strings].
  Visibility is switched by the RGS/IZ renderers on route-guidance events (`re-setting maneuver because RG
  was active before`) [L].
- HmiMain (where a future writer would live): `CPxyNavigation::CRG_GuidanceActive` (vtable 0x08d2d5f4) and
  the nav function at proxy+0x14b8 that `CNaviMainController::onDevGuidanceActive` (0x0831cfb4) reads with
  getter 0x0898ce34 (registration 0x0831b00a, same AddListener shape the plugin already uses for C4) [P].
  This is the gate a writer must use; not implemented in rc1 (needs new E61-only addresses + review).

## 5. Send path from HmiMain — what is known
- HmiMain → MOST: `CSvcFunctionProxy` objects → `CSvcPlatformHB::CSvcMTPHandler` →
  `GMTP::CGMTPQNXChannelClient` (QNX channel to the MTP router in CicHighEceUsaSecond, which also hosts
  `MostOverIP` server and `MtpHmi.HBMOSTDevice`) [P names, L flow].
- Usable today: only the generated proxies HmiMain already has (e.g. `CPxyHUD_Terminal::CHUDSelection`,
  ConnectionMaster 0x03 the plugin already calls). HUD_Terminal 0x200–0x22b have **no** proxy function in
  HmiMain [P: 12 HUD_Terminal symbols, only CHUDSelection].
- Options for rc2 (each needs RE + review before any car write):
  1. Clone a `CSvcFunctionProxy` with another FktID on the HmiMain HUD_Terminal proxy and use its
     generic send (needs the CSvc parameter/stream ABI) [G].
  2. Build an MTP telegram and send it through HmiMain's `CGMTPQNXChannelClient` (needs telegram layout,
     thread rules, session/handle allocation) [G].
  3. Fake the CIC nav's own inputs (`RG_NextManeuverDescriptor`, `IS_DistanceToNextManeuver`) — the CIC
     renderer would draw everything incl. bargraph; cross-process, invasive [G].
- Conflict: the CIC renderer owns the instances/sessions on the HUD while connected; a second writer must
  reuse them and only while CIC guidance is idle, or HUD content may flicker/fight [G].

## 6. Not found / open
FktID→name for 12 functions; parameter byte layout (MOST convention would be big-endian, strings with an
encoding byte + NUL — unverified); instance id value; HUD coordinate space (64x64 used in rc1 is ours);
whether the HUD keeps instances after the CIC renderer hides them.

## 7. rc2 round (01.12.2026): send path, payload, sniff, guidance gate

### 7.1 How MOST really leaves the CIC [P names/strings, L flow]
- The MOST stack (HB "MOSTSubSystem", `CHBMOSTMessageRouter`, `CGMTPManager` = MTP server,
  `MOSTServiceBroker`, MostOverIP server) lives **inside CicHighEceUsaSecond**. Hardware: INIC
  (`/dev/inic/flasher` for updates) + `devn-mlb.so` (io-net MLB driver, packet channel).
- Other processes are MTP clients over **QNX named channels `mtp%02X-in` / `mtp%02X-out`** (one pair
  per client port, CicHigh strings 0x09736190/0x0973619c; `name_attach` server side, HmiMain uses
  `name_open` + `GMTP::CGMTPQNXChannelClient::sendMsg/receiveMsg`). Handshake messages seen in the
  server: MT_SYNC_INIT_RESOURCE, CommunicationReady, ChannelDisconnected, HeartBeat, sender-handle maps.
- So a raw writer would need either (a) a **new MTP client** (own port, registration handshake,
  telegram layout, sender handles) — protocol not reversed; or (b) injecting telegrams into
  **HmiMain's existing client** — layout + session/handle rules not reversed, and it shares HmiMain's
  sender handle with the HMI. Both are new protocols; neither needs credentials or patching, but
  neither is proven. No `/dev` node or library offers "send MOST telegram" to an arbitrary process.
- HmiMain itself has only the generated proxies; HUD_Terminal there = `CHUDSelection` only.
→ **Send path NOT proven. No writer in rc2.**

### 7.2 Payload (CicHigh call sites) [P counts/order, G encodings]
- CreateInstance 0x200 (`createHUDInstancesForNavi` 0x088f573c): per session index s: `clear(s)`
  0x08e3241c, param A `set(s, type)` 0x0890a064 (TopFrame 8, children 1..), param B `set(s, parent/0)`
  0x0890a0d8, param C `setString(s, name)` 0x0890a14c ("TopFrame", "GuideIcon"...), finalise 0x08e31530,
  `sendAck(s)` 0x08e31c68. Session 1 = TOPFRAME_SESSION_ID.
- ImageAddPolygon 0x21d (0x08905ed8..): params u16 instance (0x0890d8e0, `extu.w`), 32-bit value
  (0x0890d954, likely point count or colour), u8 (0x0890d9c8, `extu.b`, likely path op / fill flag),
  pointer to point array (0x0890da3c).
- Byte serialisation is done by the generic HB function-object code (0x08e2ef70 / 0x080aa964 /
  0x080aa9aa) — not traced; MOST convention (big-endian, string = charset byte + bytes + NUL) is a guess.
- No FBlock XML / catalogue for 0x82 in fs0 (no "HUD_Terminal"/"TextareaSetText" catalogue strings;
  function names exist only in error counters/log text) [P by search].

### 7.3 Read-only sniff of the CIC's own HUD traffic
- CicHigh has a built-in tracer: `HBDebug_addMOSTFilter(fBlockKey, functionID)` / `internalOptolyzer`
  (string 0x096d7598), output through the HB trace system (`/dev/mv2trace/`, multicore). Using it means calling
  debug functions inside CicHighEceUsaSecond over a debug channel whose protocol is not reversed → not
  done (it is a control action on the CIC, not passive).
- The CIC→HUD telegrams never pass through HmiMain → **no passive sniff from our plugin/libcicaa**.
- What rc2 can log read-only from HmiMain: CIC guidance active (§4) and the HUD's own HUDSelection
  status (HUD present + what the driver selected), see 7.4.
- To close the gap without touching the CIC: an external MOST analyser (Optolyzer-type) on the ring
  during factory guidance would give the exact 0x82 telegrams (instance ids, bytes) — out of our tools.

### 7.4 Guidance gate wired (plugin, read-only) [P]
- `CPxyNavigation` getInstance 0x0898a85c(0) (FBlock 82 dec); `CRG_GuidanceActive` at proxy+0x14b8
  (proxy ctor 0x08988748 → 0x089880cc; vptr 0x08d2d5fc); value u32 at f+124, valid flag f+100
  (getter 0x0898ce34, valid 0x08a6cf90). Users: CNaviMainController::onDevGuidanceActive etc.
- `CPxyHUD_Terminal` getInstance 0x08a473f0(0); `CHUDSelection` at proxy+0x6c0 (vptr 0x08d3a138); value
  u16 at f+124 (getter 0x08a47548; CStHUDController::onHUDSelection).
- Subscription: the plugin's `iba_list(...,1)` = HmiMain 0x0822b430 = `08a6d048(func+80, target, cb)`,
  the same registration CNaviMainController (0x083202f0) and CStHUDController (0x084cc694) use.

## 8. Upstream cross-check (18.12.2026, josemalm32 research/hud-nav-guidance 70299eb)
Upstream did the same static RE on **their** CicHighEceUsaSecond (HIGH_ECE_USA; addresses not ours) and
reached the same wall: no MOST/MTP send path, FBlock/InstID resolved by the HB registry at run time,
"capture the MOST traffic first". Adds to our table (by the order of the `re-init` error counters,
`mCreateInstance…mFrameAddItemErrorCount` loaded from this+0xBA2..0xBA8 in that order; [U] = upstream,
not re-checked on our binary): **0x20E = SwitchVisibility**, **0x227 = PotentiometerSetValue**
(distance bargraph); 0x200/0x204/0x210/0x21D/0x22B agree with ours. Their proxy member→FktID map also
lists 0x201, 0x203 (HUDSelection, onHUDSelectionSTATUS), 0x205, 0x211, 0x215, 0x218, 0x219, 0x21B, 0x21C,
0x21F, 0x220 (reInitKombi), 0x226, 0x229, 0x247, 0x300, 0xC00–0xC05. Nothing to port; the send path is
still the blocker (§7).
