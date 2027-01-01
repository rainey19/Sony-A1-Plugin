# Third-party lenses on a Sony SEL14TC (ILCE-1 4.00)

This page records how the camera refuses a third-party lens behind a SEL14TC, and what the plugin's
**3rd-party Lens + TC** setting changes. All addresses are CP addresses for official firmware 4.00.

The setting is not in a release yet. It has to be built from source (see `src/README.md`).

## What the camera does

The SEL14TC answers with its own identity instead of the lens's: lens ID `0x80FE`, no lens name, and
21 supported messages. A SIGMA 300-600mm F4 DG OS on its own advertises 34. The converter also
advertises message `0x4E`, whose first data bit is set for this combination. The same Sigma behind a
Viltrox 2x converter looks identical to the lens alone, so it is not affected.

| Address | Meaning |
|---|---|
| `0x01486C2C` | Pointer to the lens record (`0x01AD5C70`) |
| record `+0` | Message 1; from `+1`, bit *n*-1 means message *n* is supported |
| record `+33` | Message 7, lens identification; lens ID at `+43` |
| record `+451` | Message `0x4E`; bit 0 of `+452` refuses the lens |
| `0x0148700C` | Startup state: 6 or 7 running in live view, 9 running in USB mode, 20 refused, 19 power-down, 0 off, 1 full start, 2 resume |
| `0x01487014` | Startup step; 34 waits for message `0x4E` |
| `0x0123CF98` | 100 flags: messages the CP may send to this lens |
| `0x0156E986` | Set to 1 to make the CP power the lens down; the CP clears it |

A **full start** reads the identification and message `0x4E`. A **resume**, used after the power
switch, reuses the remembered lens and skips both, but rebuilds the message list.

### Lens specification

Message 8 starts at record `+68`. Bytes `+85` to `+90` are plain decimal (BCD), high byte first: shortest
and longest focal length, then the widest aperture at each.

| Setup | `+85` to `+90` | Meaning |
|---|---|---|
| FE 100-400mm GM | `01 00 04 00 45 56` | 100-400 mm f/4.5-5.6 |
| FE 100-400mm GM + SEL14TC | `01 40 05 60 63 80` | 140-560 mm f/6.3-8.0 |
| Sigma 300-600mm, with or without SEL14TC | `03 00 06 00 40 40` | 300-600 mm f/4, not corrected |

With a Sony lens the converter rewrites these values itself, and adds `+ 1.4X Teleconverter` to the name
at `+379`. With the Sigma it does neither.

### Live values

The newest message 5 and message 6 carry the live values in numbered blocks. Their raw buffers are around
`0x08000500`, outside the memory this plugin reads. The camera also keeps decoded values in ordinary memory:

| Address | Meaning | Confidence |
|---|---|---|
| `0x01471BB4`, `0x0147604E`, `0x01521DDE` | Current focal length, in tenths of a millimeter | Confirmed against photo EXIF |
| `0x0123B64C`, `0x0123B67C`, `0x0147C71A` | Set aperture, 1/256 EV, offset `0x1000` | Confirmed against photo EXIF |
| `0x0147196E`, `0x01471AFA` | Set aperture, F-number x 100 | Confirmed against photo EXIF |
| `0x0123B57A` `+1/+2`, `+3/+4` | Widest and smallest aperture used by exposure, 1/256 EV, offset `0x1000` | Likely, from code |
| `0x020E21DC` | History of decoded messages, 32 entries of 148 bytes; newest index at `0x0156CA0F` | Likely, from code |

With the Sigma and SEL14TC all of these hold the uncorrected values. The plugin does not change them: the
block at `0x014717F4` also feeds autofocus.

A diagnostic build (`build.py --lens-live-log`)
saves snapshots of these regions after each use of the shutter button. `a1_manager.py fetch-log` reads them
and `tools/decode_lens_live.py` searches them for known values.

## What the setting changes

| Address | Stock | Changed | Effect |
|---|---|---|---|
| `0x003AE68C` | `40 F0 F6 81` | `AF F3 00 80` | Startup continues when bit 0 of `0x4E` is set |
| `0x009894E4` | `40 78 08 42` | `B8 F1 3C F5` | Calls a 40-byte routine at `0x00F41F60` |
| `0x001561D8` | `4F F6 FF 70` | `EB F1 D6 D6` | Calls a 120-byte routine at `0x00F41F88`, see [Values on the screen](#values-on-the-screen) |

The first routine adds messages `19 1B 1C 1D 1F 22 28 2E 2F 34 35 3A 3B 3C 3D 3F` (hex) to the list, which
autofocus needs. It acts only on devices that advertise message `0x4E`.

A lens that was refused before the changes were loaded is restarted once. A lens resumed with the short
list is already running, and a restart would cut its power and jolt the stabilizer. The CP looks up the
list for every message it sends, so the plugin switches on the missing entries in place. It does this
only when both of these hold, and otherwise restarts the lens:

- The record still holds the replies to messages `0x3D` (`+313`) and `0x3F` (`+377`), which only a full
  start with the longer list fetches.
- Feature bits 8 to 13 of the `0x3D` reply (low six bits of `+315`) are zero. They select transfers that
  the CP sets up during lens startup, using the list as it is then.

All changes are in RAM. The plugin checks the three whole 4 KiB pages before and after each change. The
changes are removed for USB and when the setting is off, and are checked again after a wake.

Turning the setting off does not disconnect a lens that is already working. It goes back to stock
behaviour when the lens is next refitted.

## EXIF correction

`libmpr.so` on the Linux side builds the tags of every JPEG, HEIF and RAW from a table of 32-bit values
filled in by `_make_add_if_t()` (offset `0xE2AE0`). The plugin redirects the one pointer used to call it
(`.got.plt`, offset `0x2FE6D8`) and corrects the table right after Sony's function returns:

- Focal length, 35 mm equivalent and focal range: x 1.4.
- F-number and widest apertures: one stop smaller, using the marked values (f/4 becomes f/5.6).
- Lens name: `+ 1.4X Teleconverter` is added, as with Sony lenses.

Sony's private maker note repeats the lens values, and the same function gets it as tag lists (record
`+0x38` and `+0x58`, sizes at `+0x30` and `+0x50`). The plugin corrects these fields too, matching what a
Sony lens on the converter records:

| Tag | Offset | Field | Change |
|---|---|---|---|
| `0xB02A` | `+1` to `+6` | Lens range, as in the lens record | x 1.4, one stop |
| `0x9416` (ciphered) | `+0x71`, `+0x73`, `+0x75` | Current, shortest and longest focal length, mm x 10 | x 1.4 |
| `0x9416` (ciphered) | `+0x10`, `+0x12` | Set and widest aperture, 1/256 EV | + 250 |
| `0x9050` (ciphered) | `+0x48`, `+0x68` | Set aperture, 1/256 EV | + 250 |

If only the standard tags are corrected, ExifTool compares 420 mm with the maker note's 300 mm and reports
a 1.4x crop sensor. Its circle of confusion, field of view and hyperfocal distance follow from that.
The maker note's lens ID (`0x80FE`) is left as it is. Both files of a RAW+HEIF pair share `0x9416` and `0x9050`,
but each has its own `0xB02A`.

It applies only while the lens ID is `0x80FE`, message `0x4E` bit 0 is set, and the photo still has that
lens's own range and apertures. No CP memory is changed. Limits:

- Photos taken in the first second or two after a start, wake or lens change may be uncorrected.
- Movies are not corrected.
- Only a zoom has been tried. A prime that reports its range differently may be left uncorrected.

## Values on the screen

The CP draws the F-number in live view and in the viewfinder itself. `appFw.so` only tells it where the number goes
and whether it is visible. The draw function at `0x001561AC` gets F x 100 from `0x0059F088`, which has no other
caller, and formats it as `F%d` or `F%01d.%01d`. Shutter speed and ISO appear to work the same way.

The plugin moves that number one stop just before it is formatted. Its routine acts only while the lens record shows
the converter's own ID (`0x80FE`) and bit 0 of message `0x4E`, so other lenses are never changed. It knows the marked
1/3-stop values from f/2 to f/64 and the 1/2-stop values from f/2.4 to f/27, and leaves anything else as it is. The
result cannot reach aperture control, exposure or autofocus.

`appFw.so` keeps its own copy for other uses. It arrives as event `0x201B` (loop at `0x2EF77B8`), 20 bytes with
16-bit F x 100 values: the set aperture at `+8` (0 until known), and the widest and smallest aperture at `+14` and
`+16`. A second pair at `+10` and `+12` is not used by the loop. The plugin redirects the loop's `osal_msg_size`
pointer (`.got.plt`, `0x509FB40`) and moves the three values one stop before the loop uses them. Events only come
when the aperture changes, so when the converter is identified later, the plugin queues the loop's own notification
(type `0x8E`, sent through `0x28E5BEC`) with the corrected values.

Absolute aperture requests, for example from a remote app, are turned into a number of steps from the app's value, so
they should still match. From reading the code, one function takes the value itself: an aperture registered for
Recall Custom Hold with this lens is likely to be set one stop narrower than shown.

The camera does not show the focal length (event `0x2053`, in mm x 10), so that is not corrected.

## Status

| Function | Status |
|---|---|
| Recognized, aperture shown, AF-S, AF-C | Worked on a camera with the same code changes, loaded over USB |
| Loading from the plugin, restart of a refused lens | Worked on a camera |
| Restart of a lens resumed after the power switch | Worked on a camera, but visibly jolted the stabilizer |
| Switching on the messages in place, without a restart | Worked on a camera after power switches, no stabilizer jolt |
| Aperture, focal length and lens name corrected in standard EXIF | Worked on a camera in RAW and HEIF |
| The same in the maker note | Worked on a camera, including both files of a RAW+HEIF pair |
| Aperture corrected in `appFw.so` | Worked on a camera, but this is not the number shown in live view |
| Aperture corrected where the CP draws it | Worked on a camera in the viewfinder and on the rear screen, in all DISP views; other lenses unchanged |
| Stabilization | Appeared to work on a camera |

Only the SIGMA 300-600mm F4 DG OS has been tried. Before fitting any other lens, check that the
converter's front element clears the rear of the lens at every zoom and focus position.

## Report file

When the setting is on, the plugin writes `A1LENSTC.TXT` to the card. Values are hexadecimal.

| Event | Meaning |
|---|---|
| 1 / 2 | Changes loaded / removed |
| 3 | Lens restart requested |
| 4 | Lens ready, or no action needed for this lens |
| 5 | No lens became ready within about 10 seconds |
| 6 | Missing messages switched on in place |
| 7 | EXIF correction. `0`: ready. Otherwise four bytes, high to low: photos seen, photos corrected, maker notes corrected, and why the last maker note was not (1 tags not found, 2 other lens ID, 3 other range or already done, 4 other focal range) |
| 8 | EXIF correction not available: `libmpr.so` differs from 4.00. The rest still works |
| 9 | Screen correction ready |
| a | Screen correction not available: `appFw.so` differs from 4.00. The rest still works |
| 10-16 | Fault; the changes were not loaded, or could not be removed. Switch the setting off and on to retry |

`code` and `step` are the startup state, `allowed` is the number of messages the CP may send, and
`m4e` is the data of message `0x4E`.
