# SDK menu geometry

The ABI 1 types `vmod_menu_control` and `vmod_styled_menu_control` place a
control at its center. Coordinates are fractions of the native content area.
`x` increases from the left, `y` increases from the top, and `width` is a
fraction of content width. `vmod_menu_surface.width` and `.height` report the
content dimensions. Use these dimensions for layout decisions instead of the
outer window size.

On the main menu, use `add_menu_entry` with a registered PNG artwork to add
a square shortcut. Use a transparent symbol without a button background.
The adapter fits the symbol without stretching it. Shortcuts fill the bottom
right corner from right to left in ascending `position` order (0 through 5).
Ties follow registration order. Each square is 88 reference units wide with
a 12-unit gap. The update button, when available, goes to the left of the
shortcuts. Entries without artwork keep their place among the stock buttons.
Both kinds use the existing menu entry limit and callback contract.

For a styled control, multiply `height` and the preferred `font_size` by
`min(content_width / 1360, content_height / 768)` to convert reference units
into content units. A zero font size omits the text node. Artwork uses
`width` and the scaled height, with a minimum height of one reference unit.
The adapter compensates for the native parent transform when placing controls.

Styled captions use the control width as their horizontal text budget, with an
inset for centered captions on the standard action button art.
The adapter measures the native font and reduces the preferred scale when
the caption exceeds that width. It preserves the text and refits it after
updates, including while editing. `VMOD_MENU_ALIGN_LEFT` and
`VMOD_MENU_ALIGN_RIGHT` anchor the fitted text to the corresponding edge of
the width budget. Without either flag it stays centered. Artwork, click
bounds and action IDs stay tied to the control geometry. Allow captions enough
width to remain readable in narrow windows and reserve vertical space for any
explicit line breaks.

Styled labels and HUD text ending in a Unicode ellipsis (U+2026) show three
bouncing periods at the end of the caption. Submit the same text throughout a
wait. The adapter handles motion and reserves space for the dots while fitting
the label. Use three ASCII periods for literal punctuation in labels. A styled
button whose entire caption is three ASCII periods shows the same animation
during input capture. Editable fields always display literal text.

Legacy pages derive text size and button height from content height. Their
buttons reserve an inset for text. Both page kinds use Vector's stock Back
translation for the Platform-provided control. The styled control may be
suppressed with `VMOD_MENU_NO_BACK`. The default Back action remains zero.