# How a Zone Controller is connected to the boiler

What tado does about the connection between the boiler and a device that switches it, and what this bridge does with no server. For V3+ and older; tado X is left out. Nothing here was tried on hardware.

**Marks:** **[D]** what the tado app or tado's app for installers does, or what tado's help pages (by article number) and its manuals for professional installers say; **[I]** our inference. The manuals are version 3.2: 104210 (wired thermostat), 104204 (receiver), 104172 (receiver with hot water control), and the older 101961 (extension kit).

## In short

- **The connection is told, not detected.** The owner or the installer chooses it, and tado's server gives the device a number for it, tag `015d` **[I]**. The device reports that number back and does not look at its wires (`freedo/docs/PROTOCOL.md:631-633`) **[D]**.
- **71 is OpenTherm** (`:670`), and 1, 5, 6, 7 and 9 are relays (`:680`) **[D]**. All captured thermostats had 71 (`:664`).
- **What a receiver reports is not known.** It has the same choices, below, but no capture of one on OpenTherm was found.

## The connections

The code is what an installer picks in the menu on the device (104210, steps 4 and 5; 104204) **[D]**. A receiver has no screen, so there it is done on the wireless sensor.

| Code | Connection | Hot water control |
| :--- | :--- | :--- |
| R01 | Relay, potential free or 230 V | No |
| D01 | OpenTherm | Yes |
| D07, D05 | Vaillant eBus. D05 with a VRC 430 or 470 | D07 only |
| D17 | HT-Bus | Yes |
| D31, D27 | EMS bus, EMS+ bus | D31 only |
| D24 | UBA bus | Yes |
| D57 | Chaffoteaux eBus, BridgeNet | Yes |
| D62 | BS-Bus | Yes |
| D45 | Wolf eBus | Yes |
| D37 | Viessmann KM-Bus | No |
| A01, A07, A08 | 24 V: Junkers 1-2-4, Vaillant 7-8-9, Wolf 1-2-3 | No |

- **From the factory it is a relay,** which needs no set-up **[D]**.
- **Which number belongs to which code is known for OpenTherm alone.**
- **The receiver with hot water control has no codes.** Its test buttons, held for 5 seconds, show a colour: green for two relays, fully pumped (from the factory); yellow for one relay, a combi boiler; blue for two relays, gravity fed (104172) **[D]**.

## How tado sets it

- **By the owner:** the tado app asks for the old controller or the boiler and shows the steps. It sends which one was chosen, and the server knows the connections of each boiler **[D]**. tado then configures the device by itself (3387234) **[D]**.
- **By an installer:** in the menu on the device. It takes up to 2 minutes to load, and saving is followed by a download (101961) **[D]**. So it most likely needs the server **[I]**.
- **By an installer, from afar:** tado's app for installers scans the bridge's code, offers the connections, and hot water control as an option, and has the server set them **[D]**. This also works for a device that is already in the home **[D]**.
- **Later,** for a new boiler, the devices are configured again in the same way (3657753) **[D]**. The device is not removed. Its room and schedule should stay **[I]**.

## How tado checks it

- The manual has the heating turned to maximum for 3 minutes, then off again **[D]**.
- **E10** on a device means that the wires do not match the setting (3405531) **[D]**.
- **tado's app for installers has a check.** It shows the temperature of the water that leaves the boiler, or says that the digital connection could not be verified and that no data can be read from the boiler **[D]**.
- The owner's app does not say that a boiler no longer answers **[D]**. A thermostat that loses it goes on with its last readings, so unchanged ones prove nothing **[I]**.

## The highest water temperature

- **It is optional.** With none, a thermostat on OpenTherm stops at the highest temperature that the boiler reports, or at 70 °C if it reports none (`freedo/docs/PROTOCOL.md:1892-1896`) **[D]**. What a receiver does then is not known.
- **A relay cannot pass one on.** Its limit is set on the boiler.
- **What tado offers** is in [`tado-app-flows.md`](tado-app-flows.md), "Limits".

**This bridge** (fork owner, 2026-12-24) takes 30 to 75 °C or none for each Zone Controller. What a server had is taken over once, when it is first seen, and stays. A new device has none, and nothing waits for it.

**One case still asks.** A Zone Controller has a server's documents and its limit was not seen. A document without one would lift a limit that may protect underfloor heating, so the owner says which, or none. A device on a relay is not asked for, until its connection is changed. A reset does not answer the question either, as the limit protects the floor and not the device: only a device that never named a connection counts as new.

## Hot water temperature

The app shows a temperature if the server says that the home's hot water can have one, else on and off **[D]**. It needs a digital connection with hot water control **[I]**.

**This bridge** (2026-12-26) **[V host]** gives the hot water a temperature if the device that switches it reports 71, OpenTherm. A relay stays on and off, as does another digital connection such as eBUS: a temperature from a server stays there, and cannot be set here.

- **The limits** are 30 to 65 °C, or up to the boiler's own limit if that is lower: `0471` in the device's `hvac/config` report (`freedo/docs/PROTOCOL.md:1909`) **[D]**. It is kept over a restart.
- **Setting it by hand** is the manual change of a zone, with the hot water's zone, `6240`=2, `6260`=1 and the temperature in `6280`, as captured from the cloud (`:376-388`) **[D]**.
- **Plain "on"** takes the last temperature, else the schedule's, else 55 °C, the cloud's in a capture (`:208`) **[D]**. The last one is forgotten when the bridge restarts.
- **A schedule** made before the limit was known is kept, and run at the limit.
- **Every message is held to this.** A temperature from before is lowered to the limit in the next one, and left out once the device is a relay.
- **The water's own temperature** is `045a` in the `hvac/mon` report. The device sends that by itself when the value changes, and the bridge answers it with no server too **[V host]**. So it should come without a server **[I]**, but no capture without one was seen. An idle boiler may send none for hours (`:1873-1875`) **[D]**, a boiler may not measure it at all, and after a restart it is not known until the next report.
- **A receiver on OpenTherm is untested.** Only wall thermostats were captured doing this.

## For the config page

1. Show what the device reports. If it reports nothing, or the owner wants to change it, ask "Is it connected to the boiler by OpenTherm?" (fork owner, 2026-12-24). The question is about the wires and not the boiler, as one that knows OpenTherm can also be switched by a relay.

   | Answer | Set |
   | :--- | :--- |
   | Yes, by OpenTherm | 71 |
   | No, it switches the boiler on and off | 1, a relay |
   | It is not connected to the boiler. Only for a thermostat that only measures | 200 |
   | Something else, such as eBUS or EMS, or not sure | Nothing. What the device reports is kept |

   It is asked of the device that lacks it. A Zone Controller also waits for the thermostat that measures one of its zones, and then says so.

   What it has already is not offered again. So a device with another relay number, such as 6, keeps it.

2. A receiver with hot water control has relays alone, by its manual, so it is not asked. If its number is not a relay's, the page offers to set one.
3. Ask for a confirmation. A thermostat loads other software for another number. With a wrong one the heating stops, or the boiler may stay on, as a relay keeps its last state.
4. Offer the highest water temperature for OpenTherm, and for any other connection that lacks one (`water_max` in the device's needs), with tado's ranges beside it: 50 to 60 °C for a boiler, 35 to 45 °C for underfloor heating.
5. **Not built yet.** For OpenTherm with no readings, say "No data from the boiler. Check the wiring and the connection."

## Not known

- What number a receiver has for each code, and what it does with no limit or a lost connection.
- Whether a receiver takes 1 for a relay. **For a wall thermostat it is known well enough:** 1 is what one falls back to when its number is 0, as from the factory (one hardware type excepted), and 1, 5, 6, 7 and 9 all start the same relay (`freedo/docs/PROTOCOL.md:654-658, 680`) **[D]**. For a receiver it is **[I]**.
- Whether the installer menu opens with no server.
