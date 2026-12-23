# Microphone in Android Auto on our E61: not working yet (help welcome)

Short version: the steering-wheel voice key starts the Google Assistant inside Android Auto, the phone opens the
microphone channel and acknowledges every frame we send, but the frames are silent, because the CIC refuses to give
the car microphone to Android Auto. Phone calls over Bluetooth use the same microphone and work fine.

If you have an idea, a log from a car where it works with a similar setup, or know how the CIC decides this,
please open an issue. We would be very happy to hear from you.

## The car

| | |
|---|---|
| Car | BMW E61 525xd, LCI |
| Head unit | CIC HIGH, software 4.6.11, HmiMain `B1003-500-0947B` (Build 51) |
| Options (FA, relevant ones) | `$609` navigation Professional, `$610` head-up display, `$612` BMW Assist, `$616` BMW Online, `$620` voice control, `$633` mobile phone preparation with Bluetooth |
| Phone module | ULF2 high (MULF2), microphone wired to the phone module, audio to the CIC over MOST |
| CIC coding (read 24.11.2026) | `SVS = aktiv`, `MIC_OVER_MOST = aktiv`, `MICROPHONE_0A = no_microphone`, `MICROPHONE_SENSITIVITY = l4_mic`, `API_TYPE = mulf2_high`, `DATACOM_INTERFACE = tcu_mulf`, `REMOTE_HMI = aktiv` |
| BMW voice control | does nothing in this car, with or without Android Auto (Russian menu; no Russian speech data on the CIC) |

## What we tried (all parked, all with logs)

| Try | Result |
|---|---|
| Own route: request audio connection `0x31` (as upstream 1.1.2) | refused, `err=66`, every time |
| `0x2E` (eSRC_MIC → eSNK_SDS) and `0x2C`, route `up-nofab` as upstream's later version | refused, `err=66`, 3 tries per press |
| Reading `FACBMIC` (io-audio capture, all 4 voices) without a granted connection | only zeros |
| Letting the CIC's own voice-key handler run (route `cic`) | no connection appears, zeros |
| The published `nosvs.on` option of [wdijahah/bmw-cic-mmi](https://github.com/wdijahah/bmw-cic-mmi) (their issue #32), ported as `nosvs.txt` | the change is applied in this firmware (found and patched), but `0x2E` and `0x31` are still refused with `err=66` |
| Not announcing a microphone at all, so the phone uses its own | Android Auto does not start any more |
| Gemini Live over Bluetooth as a normal call | works, but it is a phone call: the CIC switches to the call screen, so it is not a solution |

## What we think (not proven)

The microphone belongs to the phone module (ULF2) and reaches the CIC over MOST. The CIC seems to give it out only
inside a phone call or to its own speech dialog, and BMW's speech dialog is not working in this car. On cars where the
microphone is wired directly to the CIC, or where BMW voice control works, the connection is granted.

Things not tried yet: switching the CIC language to English (BMW speech data exists for it) and checking whether BMW
voice control starts and the connection is granted then.

The code for all routes is in this branch (`mic.txt`, see [MIC2.md](MIC2.md)); the `nosvs` port is not included here.
