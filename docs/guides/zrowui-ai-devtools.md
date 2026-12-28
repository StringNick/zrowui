`zrowui` is one program without dependencies. You need it to make a new app and to pack a finished one. In between it takes pictures, compares them and writes code for other languages. This guide shows the parts that people use most. Every command with its options is on the page [Commands](/docs/cli/).

## Pictures

```sh
zrowui shot --scene counter --out counter.png
zrowui diff --a before.png --b after.png --heatmap changes.png
```

`diff` says how many pixels changed and marks them. The scenes are built in. For your own views, save a picture [from a test](/docs/guide/zrowui-ui-testing/).

## Help for a coding agent

```sh
zrowui install-skills --dir . --llms
```

This puts short instructions for coding agents into your project, one for each topic, and an `llms.txt` with an overview. An app made with `zrowui new` has them already. Run it again after an update of zrowui.

## A plugin

A plugin is a library that adds a view to an app written in another language.

```sh
zrowui ext-init --name my-editor --out-dir ./my-editor
zrowui ext-codegen --manifest ./my-editor --out-dir ./my-editor/gen --target all
```

The first command makes the package. The second writes the code that TypeScript and C need to call it. Do not edit what it writes. Change the plugin and run it again.

## Bindings for the engine

`zrowui codegen --out-dir ./generated` writes the constants and layouts of the engine for TypeScript, C and shaders. You need it only if you [drive zrowui from another language](/docs/guide/zrowui-ts/).
