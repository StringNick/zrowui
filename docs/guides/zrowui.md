A zrowui app has three parts. The **state** is your data. `view` turns the state into an interface. `update` changes the state when something happens. You never touch a widget: you change the data, and the engine changes what is on the screen.

This guide builds a small task list with those three parts.

## The state

Start with what the app has to remember. Here it is a list of tasks and the text that is being typed.

```blood app/guide_examples/todo.blood#state
```

## The messages

Next, list everything that can happen. Each line is one message.

```blood app/guide_examples/todo.blood#messages
```

A button does not run code. It carries a message, and `update` decides what the message means. So there is one place where the state changes, and that is where you look when the state is wrong.

## Changing the state

```blood app/guide_examples/todo.blood#update
```

If you add a message and forget it here, the program does not compile.

## Drawing it

A view is made of functions that return views. This one draws a single task:

```blood app/guide_examples/todo.blood#row
```

`with_key` gives the row a name that belongs to the task. When the list changes, the engine uses it to see which row is which. Use an id from your data, not the position in the list. `with_test_id` is a name for tests.

The whole window is a column with a field, a button and the rows:

```blood app/guide_examples/todo.blood#view
```

An ordinary `if` shows or hides something, and an ordinary `for` draws a list.

## Running it

```blood app/guide_examples/todo_app/main.blood#main
```

`run_text` also hands `update` the text of the field. An app without a text field uses `run`, where `update` gets the state and the message.

## Several windows

An app with more than one window is an `impl Windows<Win, Msg>` for its state, shown with `run_windows`: the state says which windows there are, and they open
and close after it. `app/notes_demo` is a whole one. On Linux the desktop decides where a window stands, so an app can neither read nor set its place there. The
desktop also decides whether `desk.front` brings a window forward or only marks it.

On a Mac such an app has a menu bar. "Quit" and "Close Window" are there from the start, and `Windows.menu` adds the menus of your own with their keys. Windows
and Linux have no such bar, so put everything that is in it into a window too.

An app that also reads from other programs, as a terminal does, starts with `run_windows_with`. It gives you a turn of your own next to the windows, and you say
there what should wake the app: something to read, or a program that ends. Slow work still goes [beside the interface](/docs/guide/zrowui-lane/), and
`run_windows_jobs` starts an app with several windows and workers.

## If something is off

- **Nothing happens on a press.** The control has no message, or `update` handles it without changing the state.
- **The wrong row animates or keeps the focus.** The rows have no keys, or the key is the position in the list.
- **The window freezes.** Something slow runs in `update` or `view`. Move it [beside the interface](/docs/guide/zrowui-lane/).

## Next

[Style and layout](/docs/guide/zrowui-style/) makes it look right, and [headless testing](/docs/guide/zrowui-ui-testing/) presses these buttons without a window.
