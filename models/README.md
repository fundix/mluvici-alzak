# Alzák · 3D-printed enclosure for M5Stack Atom Echo

A 250 mm talking desk figure. Sound travels through the smile. The head, arms, boots and lower body come off for servicing. Use the complete Atom Echo in the head or fit a separate wired speaker and place the electronics elsewhere. Route the cable through the rear waist slot or the optional right boot channel.

[Printable parts](stl/) · [Fit tests](fit-tests/) · [Two-color eyes](ams/01b-eyes.3mf) · [ESP-IDF firmware](../alzak-fw/README.md)

![Assembled figure, exploded view and cutaway showing the Atom Echo in orange and its removable cradle in blue](images/assembly.png)

**Print at 100% in millimeters.** Scaling the parts changes the fit of the electronics, magnets and cable. The geometry has been checked digitally. Print the small fit tests first to check your printer and materials.

## Choose one audio setup

All three options fit the same [01A head](stl/01a-head.stl) and [02A suit](stl/02a-suit.stl). Print the parts in **one row only** for position 04.

| Setup | Print one of each linked part | What goes in the head |
| --- | --- | --- |
| **04 · Stock** | [USB cradle](stl/04-usb-cradle.stl) | Complete Atom Echo with its built-in speaker |
| **04B · Direct** | [Speaker holder](stl/04b-speaker-20x30.stl) | Wired speaker close to the sound channel |
| **04C · Tapered** | [04C.1 tray](stl/04c1-tray.stl) and [04C.2 taper](stl/04c2-taper.stl) | Wired speaker set farther back, with a tapered passage to the smile |

Both wired holders have been printed and tested with the speaker, and both work well. 04C sounded very slightly deeper, but the difference is small. For the simplest wired build, choose 04B. For the tapered passage, use both 04C parts together. The taper does not fit 04B. See [wired speaker assembly](#wired-speaker-assembly) for the matching foam templates.

## What you need

| Item | Quantity | Specification |
| --- | ---: | --- |
| M5Stack Atom Echo | 1 | C008-C, 24 × 24 × 16.8 mm. Only setup 04 puts the complete module in the head. |
| Wired speaker | 1 for 04B or 04C | LaskaKit LA216014, 20 × 30 × 6.8 mm, 8 Ω, 2 W. Use a compatible amplifier and a two-wire lead. |
| Soft closed-cell foam | 1 gasket for 04B or 04C | Start with 0.8–1.0 mm including adhesive. Cut the template for your holder at 100%. |
| Disc magnets | **32** | **Ø 4 mm × 1.5 mm thick**. Use 24 for the body, 4 for the shoulders and 4 for the ankles. |
| USB-C cable | 1 | Straight plug with a housing up to 14 mm wide. Check the jacket against the 4.6 × 4.6 mm exit slot. |
| Filament | As needed | Green, silver or gray, white and a little black |
| Adhesive | As needed | Suitable for your printed plastic and the magnet coating |

### Magnet placement

| Joint | Pairs | Individual magnets | Pocket diameter × depth |
| --- | ---: | ---: | --- |
| Head to suit | 6 | 12 | Ø 4.25 × 1.60 mm |
| Suit to legs | 6 | 12 | Ø 4.25 × 1.60 mm |
| Right and left shoulders | 1 per arm | 4 | Ø 4.25 × 1.57 mm |
| Right and left ankles | 1 per boot | 4 | Ø 4.25 × 1.57 mm |
| **Total** | **16** | **32** | |

Use a pair of magnets in each removable arm and boot. Alternatively, glue the boots permanently to the legs and omit the four ankle magnets. Keep loose magnets away from children and check that all glued magnets are secure before use.

## Check the fit first

Print one of each test piece and one of each alignment pin with the same settings you plan to use for the figure.

- [Echo and hardware gauge](fit-tests/echo-and-hardware.stl) — Slide the enclosed module through the 24.8 × 17.65 mm opening. Check the magnet in the blind pocket, the pins in the two through-holes and the cable jacket in the edge slot.
- [Shoulder peg](fit-tests/shoulder-peg.stl) and [matching socket](fit-tests/shoulder-socket.stl) — The D-shaped peg should slide in by hand. The nominal peg is Ø 8 × 5.5 mm and the socket is Ø 8.2 × 5.65 mm, giving 0.10 mm clearance per side and 0.15 mm at the end.
- [Ankle fit test](fit-tests/ankle-test.stl) — This file contains both halves in their print orientations. Check the keyed fit and the two magnet pockets before printing the legs.

These samples are for testing only. The two pins can go into the finished model.

## Print list

Import the STL files as separate objects. The quantities below cover one complete figure, including the pins used for the fit check. Left and right refer to the figure's own sides.

| Part | Copies | Suggested color | Print notes |
| --- | ---: | --- | --- |
| [01A · Head](stl/01a-head.stl) | 1 | Green | Place the collar on the bed. Keep the smile and sound channel clear. |
| [01B · Both eyes](stl/01b-eyes.stl) | 1 | White and black | Both eyes share one file. Use either the STL or the AMS project. |
| [02A · Suit](stl/02a-suit.stl) | 1 | Silver | Place the lower rim on the bed. Keep the shoulder sockets clear. |
| [02B · Right arm](stl/02b-right-arm-thumbs-up.stl) | 1 | Green | Thumbs up, on the viewer's left. |
| [02C · Left arm](stl/02c-left-arm-on-hip.stl) | 1 | Green | Hand on hip, on the viewer's right. |
| [03A · Legs](stl/03a-legs.stl) | 1 | Green | Waist on the bed, both pegs pointing up. |
| [03B · Right boot](stl/03b-right-boot.stl) | 1 | Silver | Sole on the bed, below the raised thumb. |
| [03C · Left boot](stl/03c-left-boot.stl) | 1 | Silver | Sole on the bed, below the hand on the hip. |
| [04 · Audio setup](#choose-one-audio-setup) | 1 set | Any | Pick 04, 04B or 04C. For the stock cradle, place the broad, flat top face on the bed. |
| [05 · Ø 4 mm pin](stl/05-pin-4mm.stl) | **2** | Any | 5 mm long. One per body joint. |
| [06 · Ø 5 mm pin](stl/06-pin-5mm.stl) | **2** | Any | 5 mm long. One per body joint. |

Start with a **0.4 mm nozzle, 0.16–0.20 mm layers, 3 walls and 8–12% gyroid infill**. Inspect the layer preview around the chin, eye sockets, fingers and shoulder pegs. Add supports where you can reach them. Block trapped supports inside the head, sound channel, module slot and cable path. Clear all magnet pockets before assembly.

### Two-color eyes with one filament change

![Installed eyes, separate inserts with pupils facing down and empty eye sockets](images/eyes.png)

Choose one method and print both eyes together, flat backs down, without supports.

- **Bambu Studio with AMS** — Open [01b-eyes.3mf](ams/01b-eyes.3mf) as a project. It starts with an X1 Carbon, 0.4 mm nozzle and 0.20 mm PLA profile. Select your printer, plate and materials. Map filament 1 to white and 2 to black. Print by layer and verify the pupils in the preview.
- **Manual change** — Start [01b-eyes.stl](stl/01b-eyes.stl) in white. Switch to black **after completing 18.2 mm**. With every layer including the first at 0.20 mm, layer 91 is the last white layer and layer 92 is the first black one. For other layer heights, check the transition in the slicer preview.

### Detachable boots

![Assembled legs, exploded ankle joints and upside-down legs showing the D-shaped pegs](images/boots.png)

Keep the supplied print orientations. Print the legs in green and both boots together in silver. No filament changes are needed. Check the bridge over the waist cavity in the layer preview. Keep the magnet pockets and sockets free of supports.

The two boot rims follow different curves. Each ankle uses a keyed Ø 8 × 5.5 mm peg and an Ø 8.2 × 5.65 mm socket, with 0.10 mm clearance per side. The peg is part of the leg. The flat side faces the front of the figure. The waist interface and USB cable channel match the earlier one-piece lower body.

### Optional power lead through the right boot

![Power lead through the right boot, a cutaway and both sides of the boot](images/leg-power.png)

For a powered base, print [03A · Legs with cable channel](stl/03a-legs-power.stl) and [03B · Right boot with cable channel](stl/03b-right-boot-power.stl) in place of the standard 03A and 03B. Keep the standard 03C left boot. The right boot is under the raised thumb. Both alternatives retain the rear cable slot, original keyed joints and all magnets.

Print at 100% in the supplied orientations, legs on the waist and boot on the sole. Keep supports out of the channel. Seat the boot first and feed the free end of the wire from the sole up through the waist. The straight Ø 4.6 mm passage runs beside the ankle peg and rises toward the center of the figure. Aim for a flexible lead up to 3.5 mm across, with no plug on the end being threaded. Leave slack inside the suit and secure the cable to the base. The wired boot stays tethered until the lead is disconnected.

The [1:1 top view](templates/base-layout.svg) and [DXF outline](templates/base-layout.dxf) show the sole contact areas, not the full boot envelopes. Dimensions are in mm. The origin is the waist center projected onto the base, with +X to the viewer's right and +Y to the rear. Place the base opening at **X −25.5, Y −14.5**. The suggested Ø 6.5 mm base hole allows room to align the lead. Check the fit with your actual wire before fixing the figure to the base.

## Wired speaker assembly

Use this section for 04B and 04C. The controller and amplifier sit outside the head. By its dimensions, an Atom Echo fits in the hollow suit, with its USB cable leaving through the rear waist slot. These parts cover the mechanical installation only. Confirm the electrical connection for your amplifier before testing.

![Sections through 04B and 04C, assembled 04C and the wide side of its removable taper](images/speaker-04c.png)

Print the supplied orientation in millimeters at 100%. Both options were sliced with a 0.4 mm nozzle, 0.20 mm layers, 3 walls, 12% gyroid infill and no supports. Test the empty insert through the neck before mounting the speaker.

### 04B · Direct holder

![Head section, blue holder, speaker and orange perimeter gasket](images/speaker-20x30.png)

Print the holder with its recess facing up. Check the bridge over the wire notch. Place the speaker in the recess with its long axis vertical, diaphragm toward the smile and wires down. Center the [04B foam gasket](templates/speaker-gasket.svg) on the printed rim around the entire recess. Its outside measures 23.8 × 34.2 mm and its opening is 21 × 31 mm.

### 04C · Tray and taper

1. Print the tray with the recess up and the taper with the **small opening on the bed**. Clear any first-layer flare from the opening.
2. Seat the speaker vertically against the rear ledge, diaphragm facing forward and wires down. Keep the ledge free of thick tape. The nominal clearance in front of the driver is 2.15 mm.
3. Insert the wide end of the taper into the tray until the flange sits flush. The 5.5 mm passage narrows to an 18 × 6.7 mm outlet facing the smile. Seal the side seams with thin removable tape.
4. Center the [04C foam gasket](templates/04c-gasket.svg) around the small outlet. Its outside measures 22.8 × 12 mm and its opening is 19.3 × 8 mm.

### Mount and test either wired setup

- Secure the rigid speaker frame along its sides. Seal leaks around the frame and wire with removable putty. Keep the diaphragm, flexible surround and any rear vents clear. The orange gasket in the render compresses to about 0.7 mm. Try thinner foam if the insert binds.
- Feed the lead down through the neck. Slide the insert in from below, with the outlet toward the smile and the sloped bottom resting on the suit. Support the insert when lifting the head.
- For electronics in the base, use the [right boot channel](#optional-power-lead-through-the-right-boot). Check the lead length and connector size first. Thread the free end through the Ø 4.6 mm passage and leave slack for removing the head.
- Before final bonding, test the same voice clip at the same volume and distance. Listen for clear consonants and rattles. The fit and sound of both holders have been checked on printed parts by ear, without acoustic measurements.

## Assembly

1. **Fit the eyes before installing electronics.** Keep the same left-to-right order as on the bed when facing the figure, with the pupils low. Each eye fits only its own recess. Trim any first-layer flare and press straight in, perpendicular to the flat back. Allow about 0.15 mm clearance per side. Dry-fit both, then secure them with a little adhesive.
2. **Align the body.** Dry-fit one Ø 4 mm pin and one Ø 5 mm pin at the neck and another pair at the waist. The deeper holes are in the suit. If gluing the pins, glue them into the suit only, leaving about 1.8–1.9 mm exposed. Check that both seams close.
3. **Install the magnets.** Dry-fit both boots on the correct legs first. Mark the poles and check that every pair attracts across its joint. At each shoulder and ankle, one magnet fits into the peg tip and the other into the bottom of the socket. Seat the magnets flush or slightly recessed. Let the adhesive cure with all parts separated.
4. **Fit the boots.** Align the flats and slide each boot straight up without twisting. Check that the rims meet the legs and both soles rest on a flat surface. Leave the pegs unglued for removable boots.
5. **Choose the audio route.** For 04B and 04C, follow [wired speaker assembly](#wired-speaker-assembly), close the waist without pinching the lead and continue with step 8. For the stock 04 setup, continue below.

   **Route the USB cable.** Feed the USB-C plug up through the suit's Ø 20 mm opening from below. Connect the Atom Echo and slide it through the neck with the grille facing the smile and the USB-C port pointing down.
6. **Support the module.** Slide the U-shaped cradle sideways around the plug. The open end faces the back of the head and the sloped face rests toward the collar. Fit the head to the suit. Hold the cradle when removing the head so the module cannot fall out.
7. **Test playback and close the waist.** Play a voice clip before fitting the legs. If the module rattles, try a thin flexible shim behind it, keeping the grille and button clear. Leave enough cable slack to lift the head. Lay the jacket in the rear slot and check that the seam closes without pinching it. The slot provides no strain relief.
8. **Attach the arms.** Hold each arm near the shoulder with the flat side of its D-shaped peg facing up. Push straight in without twisting. Leave the pegs removable. Check the joints and support both boots when lifting the figure.

![Right arm with raised thumb, empty suit and left arm with hand on hip](images/arms.png)

## License

The models, fit tests and images in this folder are licensed under [CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/): share and adapt them with attribution, not for commercial use. This is an unofficial fan project, not affiliated with or endorsed by Alza.cz a.s., which owns the Alzák name and character.
