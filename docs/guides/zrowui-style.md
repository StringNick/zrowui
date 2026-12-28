A style is a chain of calls that starts with `Style.new()`. Every call sets one thing, and what you leave out keeps its default. Layout works like flexbox in CSS, so most of what you know from the web is true here.

## A card

A round picture, two lines of text and a button in a row:

```blood app/guide_examples/style.blood#card
```

Three things are worth a look:

- `row` puts its children side by side, `col` puts them under each other.
- `flex_grow(1.0f32)` on the words takes the room that is left, so the button goes to the right edge.
- `min_width(0.0f32)` lets the words get narrower than their text. Without it a long line pushes the button out, and `ellipsis` never comes.

## Space

`padding` is the space inside a box, `gap` the space between its children, `margin` the space around it. With `gap` on the parent you rarely need a margin.

| To | Write |
| --- | --- |
| Center the children along the row or column | `justify_content(.Center)` |
| Center them across it | `align_items(.Center)` |
| Push the first and the last to the edges | `justify_content(.SpaceBetween)` |
| Fill what is left | `flex_grow(1.0f32)` |
| Share the room equally | `flex_grow(1.0f32).flex_basis(0.0f32)` on each |

## Colors and themes

`Theme.dark()` and `Theme.light()` have colors with names such as `text_primary` and `bg_surface`. If you take colors from the theme, a light version of your app costs one line. For a color of your own there are `rgb` and `hex`.

The package also has components that are made from the theme: `card`, `heading`, `primary_button`, `styled_badge` and more. They are ordinary functions, so you can read them and write your own the same way.

## One look for several views

A view takes its style and keeps it. To give the same look to more than one view, hand out copies with `clone()`:

```blood app/guide_examples/style.blood#twice
```

The last one may take the style itself. To read a style, for example in a test, ask `label.get_font_size()`. It answers `.None` when the size was never set.

## Hover and press

A control that changes under the pointer needs no message and no state:

```blood app/guide_examples/style.blood#states
```

## Narrow windows

Say from which width on another layout holds. Here two columns become one below 600 points:

```blood app/guide_examples/style.blood#narrow
```

`below` asks the width of the nearest box marked with `container()`, or of the window. The layout answers it by itself, and your `view` is not called again.

## If something is off

- **A box has no height.** Its parent has none either. Give the outer column `flex_grow(1.0f32)`.
- **Text runs out of its box.** The box around it needs `min_width(0.0f32)`.
- **A child does not fill the row.** It needs `flex_grow(1.0f32)`.

## Next

[Motion](/docs/guide/zrowui-motion/) makes the changes glide. Every call of a style is listed at `Style`.
