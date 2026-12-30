A shader is a small program that the graphics card runs for every pixel. zrowui brings 23 of them. This guide adds one of your own: a drop of water that lies over a page and bends what is under it.

You write the shader once. The command `zrowui shaders` compiles it for macOS, iOS, Linux, Android and Windows, and the browser takes the text itself.

## Write the body

Put a file into the folder `shaders` of your package. It holds one function, `effect`. It gets a point of the node and answers with the color of that point.

```glsl
// shaders/tint.glsl
vec4 effect(vec2 p) {
    vec4 ink = zr_word(0);
    return vec4(mix(zr_backdrop(p).rgb, ink.rgb, ink.a), 1.0);
}
```

`zr_backdrop(p)` is what the page shows at that point. `zr_word(0)` is the first four of the numbers that your view passes. The drop of water is longer and works the same way: `app/guide_examples/shaders/lens.glsl` in the repository.

## Compile it

The command needs two free compilers, `glslang` and `spirv-cross`. If they are missing, it prints how to install them on your system. For macOS and iOS it also uses Xcode, so run it on a Mac if you ship there.

```sh
zrowui shaders app/my_app
```

If the text has a mistake, you see the name of your file and the line. If it has none, the result is in `shaders.gen.blood`, with one function per shader. Commit that file. Whoever builds the app then needs none of the compilers.

Add `zrowui_render` to the dependencies in `package.blood`, from the same place as `zrowui_ui`. The type of the compiled shader comes from there. If your project has a `Grant` for `zrowui_render`, remove it, because a direct dependency cannot have one.

## Draw with it

Give the shader to the session once. `settle` runs before a frame is drawn, so it is a good place.

```blood app/guide_examples/shader.blood#register
```

Then put it on a node by its name.

```blood app/guide_examples/shader.blood#view
```

The buttons change one number, and `eased` lets the drop glide to its new place. The view is built once for that, and the shader is not compiled again.

## Test it

A test needs no window. It draws the page and looks at single pixels.

```blood app/guide_examples/guide_tests.blood#shader-test
```

In CI, `zrowui shaders app/my_app --check` fails when somebody changed a `.glsl` file and did not compile it. It needs no compilers.

## Two stages, and why the first start is slower

A shader is compiled twice.

First its text becomes bytecode. `zrowui shaders` does that on your computer, for every system except the web and Windows. The bytecode for Windows is made on the computer of the user, from a text that the command wrote.

Then the bytecode becomes machine code. Only the driver on the computer of the user can do this, because the machine code depends on the graphics card and on the version of the driver. There are too many pairs of them, so nobody can ship it, neither you nor we.

The driver does its part when the shader is first drawn. On macOS, iOS and Windows that frame waits for it. In a window on Linux and Android a thread does the work, and only the first frame waits for it, for at most 0.25 s. In a later one the node is plain until the shader is there, and the rest of the window goes on. The driver then keeps the result on the disk, so the next start is faster. On Linux with an RTX 3070 Ti the example with the drop of water opened after 1.15 s with empty caches, and after 0.33 to 0.39 s with full ones (2 starts each). Most of the first number are the shaders of zrowui itself: a small window without the drop took 1.04 s. After an update of the driver, or with another card, the first start is slow once more.

Three habits keep this small:

- Change numbers, not the text. A new text is compiled again, a new number costs nothing.
- Register each shader before the first frame that needs it.
- Look at `shader_error()` a moment after that frame. It says why a shader is missing.

## Measure a first start

Your own computer has every shader in its caches, so you never see what a new user sees. There are two: the driver keeps one, and zrowui keeps another. On Linux one variable gives both an empty folder for one run:

```sh
XDG_CACHE_HOME=$(mktemp -d) ./my_app
```

Run it several times with a new folder each time, and compare it with a run without the variable.

## Edit it while the app runs

`register_shader_body` takes the text itself. It works on macOS, on iOS and in the browser, and it is made for editors like the shader page of our gallery. Linux, Android and Windows leave the shader out: the node stays plain, the rest of the page is drawn, and `shader_error()` names `zrowui shaders`.

## If something is off

- **Nothing is drawn.** Read `shader_error()`. If it is empty, check that the name in `LiveEffect.new` is the name of the file.
- **A shader disappears in a large window.** Check `shader_error()` after the frame for the layer size and reason. Shaders and glass share eight passes and 64 MiB of temporary textures per frame. A 5120×2880 backdrop takes six tiles and 56.25 MiB. A shader that also asks for blur uses a half-resolution copy to avoid seams. If the shader draws opaque colors without reading the backdrop, use `.without_backdrop()`.
- **It works on the Mac and not on Linux.** The shader was registered as a text. Compile it and use `register_built_shader`.
- **The buttons under it are dead.** The node of the shader takes the pointer. Give its style `.pointer_events(.None)`.
- **Some of many effects are missing.** One frame draws at most eight nodes with glass or a shader of their own. An app can have any number of shaders.
- **There is a hole in the window.** The answer has an alpha below 1. It replaces what was there, so mix `zr_backdrop(p)` into it.
