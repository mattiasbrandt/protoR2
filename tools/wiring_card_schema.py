#!/usr/bin/env python3
"""The product wiring card's shape, shared by the generator and the copy scanner.

`tools/generate_wiring_cards.py` writes the cards from docs/products.yaml, and
`tools/operator_copy.py` reads them back as operator copy. Both need the same
element id and field names. They live here, standard library only, so the
copy scanner does not need PyYAML for the checks that use it
(check_color_drift.py, check_vocabulary_drift.py, check_board_label_drift.py).
"""

# The id the page finds the cards by (data/wiring.js). Written here and nowhere
# in data/wiring.html: a page built without the cards has no plate either.
CARDS_ELEMENT_ID = "wiring-product-cards"

FIELDS = ("supply", "draw", "logic", "wires", "hazards", "source")
# A card may also carry a Set up list: what the builder sets on the product
# itself before it is wired, such as its DIP switches (#581). A card without
# one is generated exactly as before, with no `setup` key at all.
OPTIONAL_FIELDS = ("setup",)
# A wire runs `from` the product's side `to` the board's (compare "ESC 1 TX",
# "Signal, white or orange", "GND"). tools/operator_copy.py relies on that.
WIRE_FIELDS = ("from", "to", "note")
SETUP_FIELDS = ("item", "setting", "note")
