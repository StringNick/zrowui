A column with a hundred rows needs no thought. A list with a hundred thousand does: nobody sees most of those rows, so nobody should build them. A virtual list builds only the rows in sight.

## The state

The list keeps a small state beside your data. It knows how many rows there are and how high they are.

```blood app/guide_examples/lists.blood#state
```

If the rows have different heights, use `VirtualListState.variable` with a guess. The list measures the real ones as they come into view.

## The view

```blood app/guide_examples/lists.blood#view
```

`virtual_list_of` asks two questions about a row: what its key is, and how it looks. It asks only for the rows it needs. The key has to be an id from your data. With the position as a key, a new mail at the top would make every row a different one.

## Keeping it in step

After each layout the list learns how far it was scrolled. An app that implements `App` tells it in `settle`:

```blood app/guide_examples/lists.blood#app
```

```blood app/guide_examples/inbox_app/main.blood#main
```

When rows are added or removed, call `sync_keys` on the list state with the new keys. The row being read then stays where it is.

## When a part changes many times a second

An answer that is being written, a meter, a clock: each change calls `view` for the whole window. Usually that is fast enough, so [measure](/docs/guide/zrowui-measure/) first. If it is not, wrap the parts that stay the same in `KeptParts`. Each part gets a signature made from the data it shows. While the signature is the same, the part is not built again.

The risk is a signature that misses something. Then the screen shows old data. [Diagnosing](/docs/guide/zrowui-diagnose/) compares a kept window with a fully built one and names what is out of date.

## When everything is new in every frame

A trading screen or a set of meters has nothing to keep: every cell is different each time. Then building the view is itself a cost, because each frame makes hundreds of small objects and throws them away. A `ViewBuilder` writes the view into the same memory again and again.

```blood app/guide_examples/lists.blood#builder
```

Make one builder, keep it beside your state, and call `reset` before each view. Then `sess.mount_builder` takes the place of `sess.mount`. In a window of its own, `run_watched_builder` does both for you. A normal view, such as a button, goes inside with `push_view`.

It is more to write than a normal view, and most screens never need it. Measure first.

## If something is off

- **The list is empty.** It has no height. Give it `flex_grow(1.0f32).flex_basis(0.0f32).min_height(0.0f32)`.
- **Rows are missing after a scroll.** Call `virtual_sync` after layout. If it returns `true`, build the list again before drawing.
- **Blank space appears as you scroll past a tall row.** `virtual_list_kept` can reuse rows even when `axis.range()` changes. If you cache the parent, use the bounds and spacers from `last_range` in its signature. Do not overwrite `last_range` with `axis.range()`.
- **It jumps when rows arrive.** Call `sync_keys`, and check that the keys are ids.
