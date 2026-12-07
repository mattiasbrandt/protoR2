# Product image provenance

Photographs the **default** asset set carries for the Component Picker
(#316, ADR 0065), and the one picture it carries for a droid design. A
product file is `data/asset-sets/default/<id>.webp`, where `<id>` is the
Component Registry token. The **legacy** set does not carry these files.

They are identification pictures: the thing an operator matches against
the hardware in their hand. They are not a grant of rights in the product
or its design. Third-party photographs stay with their owners; see
LICENSE scope item 4.

Encoded 400x300 WebP, dark ground `#0c1525`, at most 8 KiB
(`tools/encode_product_photos.py`). Originals live in the local
`tasks/product-images/` directory and are not committed.

| File | Product | Status | Source | Licence |
|---|---|---|---|---|
| `artoo_pcb.webp` | Artoo PCB (artoo.uk) | supported | Operator-supplied product photograph of Steve Wagg's Artoo Controller v1.1 with its ESP32 clone fitted. The board design is Steve's (LICENSE item 2, https://artoo.uk). | Used with the hardware this firmware already credits. |
| `firebeetle2.webp` | FireBeetle 2 (ESP32-P4) | supported | Operator-supplied DFRobot product photograph of the FireBeetle 2 ESP32-P4 and its carrier. | Manufacturer product image, used to identify the board. |
| `hotrc_ds650.webp` | HotRC DS-650 | supported | Operator-supplied listing photograph of a pistol-grip RC radio (branded Havcybin on this shot) with a HotRC F-06A in frame. The registry row is the HotRC DS-650. | Manufacturer / listing photograph, used to identify the class of RC radio. |
| `rc_radio.webp` | RC Radio | supported | Operator-supplied product photograph of a RadioMaster TX16S handset (`tasks/product-images/elrs-radio.png`), illustrating the generic RC Radio card (#369). It was held back while the Radio Controller rows were receivers, because a handset is not a receiver. | Manufacturer product image, used to identify the class of RC radio. |
| `rc_transmitter_pwm.webp` | RC Receiver - PWM | supported | Operator-supplied product photograph of a HotRC F-06A PWM receiver. The photograph is of the box in the droid, which is what protoR2 reads. | Manufacturer product image, used to identify the receiver. |
| `rc_transmitter_sbus.webp` | RC Receiver - SBUS | supported | Operator-supplied product photograph of an SBUS receiver. | Manufacturer product image, used to identify the receiver. |
| `rc_transmitter_elrs.webp` | RC Receiver - ELRS | roadmap (operator, 2026-10-06, #477) | Operator-supplied product photograph of an ELRS receiver (SuperP-class). The controller reads no ELRS input yet (#369). | Manufacturer product image, used to identify the receiver. |
| `xbox_controller.webp` | Xbox Controller | roadmap | Operator-supplied photograph of a white Xbox 360 wired controller. EXIF: Nikon D7000, Adobe Photoshop CS5, 2014-08-29. Photographer not named on the file. | Third-party photograph; copyright holder unknown. Used only as product identification on a picker card. |
| `pca9685.webp` | PCA9685 | supported (#444) | Operator-supplied product photograph of a 16-channel PCA9685 expander board. | Manufacturer / listing photograph, used to identify the board. |
| `pololu_maestro.webp` | Pololu Maestro | roadmap | Operator-supplied product photograph of a Pololu Maestro. | Manufacturer product image, used to identify the board. |
| `isdt_esc70.webp` | ISDT ESC70 (RC ESC) | supported | Operator-supplied product photograph of an ISDT ESC70. | Manufacturer product image, used to identify the ESC. |
| `syren10.webp` | SyRen 10 | supported | Operator-supplied product photograph of a Dimension Engineering SyRen 10. | Manufacturer product image, used to identify the controller. |
| `astropixels_plus.webp` | AstroPixels Plus | supported | Operator-supplied photograph of an AstroPixels Plus board. | Used to identify the dome controller this project already speaks to. |
| `teeces.webp` | Teeces | roadmap | Operator-supplied photograph of a Teeces rear logic display. EXIF: Adobe Photoshop Lightroom Classic 13.5.1, 2025-01-14. | Third-party photograph of the board, used to identify it. |
| `hoverboard.webp` | Hoverboard, hacked firmware | supported | Operator-supplied catalogue photograph of a complete Swagtron hoverboard, not of the salvaged dual-motor board protoR2 actually talks to. Kept because it is the product a builder recognises on a bench. | Manufacturer product image, used to identify the donor vehicle. |
| `sabertooth_2x32.webp` | Sabertooth 2x32 | supported | Operator-supplied product photograph of a Dimension Engineering **Sabertooth 2x25**, not a 2x32. Kept under the 2x32 row, which the 2x25 V2 shares a driver with (#561), until a 2x32 photograph is supplied. | Manufacturer product image, used to identify the controller. |
| `flipsky_vesc.webp` | Flipsky Mini V6 MK5 | supported | Operator-supplied product photograph of a Flipsky Mini V6. | Manufacturer product image, used to identify the controller. |
| `dy_sv5w.webp` | DY-SV5W | supported | Operator-supplied product photograph of a DY-SV5W. | Manufacturer product image, used to identify the module. |
| `mp3_trigger.webp` | MP3 Trigger | supported | Operator-supplied product photograph of a SparkFun MP3 Trigger. | Manufacturer product image, used to identify the module. |
| `chirp.webp` | CHIRP Audio Trigger | supported | Operator-supplied 3D render of the CHIRP Audio Trigger Rev B (silkscreen 5C17V, dated 20260101). | Project render of the module this firmware already drives. |
| `dfplayer_mini.webp` | DFPlayer Mini | roadmap | Operator-supplied product photograph of a DFPlayer Mini. EXIF: Adobe Photoshop 22.0, 2024-12-31. | Manufacturer product image, used to identify the module. |

A droid design's picture, not a Component Registry token:

| File | Design | Source | Licence |
|---|---|---|---|
| `mrbaddeley.webp` | MrBaddeley's designs (MK4, MK4.1, MK3), named by `picture:` in `docs/droid-parts.yaml` | MrBaddeley's "Printed Droids" poster, encoded by `tools/encode_product_photos.py` (#369). | Not recorded when it was added; the operator to confirm. |

Not photographed:

| Product | Why |
|---|---|
| Body controller board GPIO (`esp32_gpio_ledc`, ESP32 GPIO / LEDC) | The MCU's own PWM. There is no separate product to hold; its card shows the running Body Controller's picture (#369). |
