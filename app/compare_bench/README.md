# zrowui in the comparison with Rune, NSH and MyGo

The scenes are those of the `benchmarks` folder of [MyGo](https://github.com/egoist/mygo/tree/v1.0.0-beta.17/benchmarks), where its author keeps an app for every engine. `main.blood` is the app of zrowui. The numbers are shown at https://ui.zrow.dev/compare/.

`runner.patch` changes the runner of that folder. It adds zrowui and the scenes `motion`, `text_zoom` and `unicode` for all four engines, counts instructions, takes apps that are built already, and moves NSH and Rune to newer versions.

To repeat it on a Mac, with Go, Rust and Blood installed:

```sh
git clone --branch v1.0.0-beta.17 https://github.com/egoist/mygo.git && cd mygo
git apply ../zrowui/app/compare_bench/runner.patch
rm benchmarks/rune/Cargo.lock
mkdir bin
for f in nsh rune; do (cd benchmarks/$f && cargo build --release && cp target/release/bench-$f ../../bin/$f); done
go build -trimpath -tags mygo_noinspector -ldflags "-s -w -X github.com/egoist/mygo.production=1" -o bin/mygo ./benchmarks/mygo
(cd ../zrowui && blood build app/compare_bench --release -o ../mygo/bin/zrowui)
BENCH_BIN=$PWD/bin go run ./benchmarks/run -runs 5 -frames 400 -idle 1s -calm 40 -out frames.json
BENCH_BIN=$PWD/bin go run ./benchmarks/run -scenes motion,text_zoom,unicode -runs 3 -frames 400 -idle 1s -calm 40 -out more.json
BENCH_BIN=$PWD/bin go run ./benchmarks/run -counter -runs 21 -idle 2s -calm 40 -out starts.json
```

Windows open while it runs. `-calm` waits for other work to end before each run, and the results name the load of every run. Leave the Mac alone while it measures: times and frames a second suffer from other work, instructions and memory hardly do.

The numbers on the site were measured on 28 December 2026 without `-calm`, while other programs kept the Mac busy. The counter, the list, the grid and the document are of zrowui 83d5dff, a commit of 0.2.2. The cards (`motion`), the changing text size (`text_zoom`) and the list in many scripts (`unicode`) came later, in 3 runs: the other engines first, zrowui 0.2.3 an hour after them. We wrote these three scenes, for all four engines. `bun run gen:compare` in the repository of the site turns the files into its table.
