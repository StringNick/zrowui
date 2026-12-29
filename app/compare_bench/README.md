# zrowui in the comparison with Rune, NSH and MyGo

The scenes are those of the `benchmarks` folder of [MyGo](https://github.com/egoist/mygo/tree/v1.0.0-beta.17/benchmarks), where its author keeps an app for every engine. `main.blood` is the app of zrowui. The numbers are shown at https://ui.zrow.dev/compare/.

`runner.patch` changes the runner of that folder. It adds zrowui and six scenes for all four engines (`motion`, `text_zoom`, `unicode`, `stream`, `reorder`, `glass`), counts instructions, takes apps that are built already, and moves NSH and Rune to newer versions.

To repeat it on a Mac, with Go, Rust and Blood installed:

```sh
git clone --branch v1.0.0-beta.17 https://github.com/egoist/mygo.git && cd mygo
git apply ../zrowui/app/compare_bench/runner.patch
rm benchmarks/rune/Cargo.lock
mkdir bin
for f in nsh rune; do (cd benchmarks/$f && cargo build --release && cp target/release/bench-$f ../../bin/$f); done
go build -trimpath -tags mygo_noinspector -ldflags "-s -w -X github.com/egoist/mygo.production=1" -o bin/mygo ./benchmarks/mygo
(cd ../zrowui && blood build app/compare_bench --release -o ../mygo/bin/zrowui)
export BENCH_BIN=$PWD/bin
go run ./benchmarks/run -counter -calm 14 -runs 21 -idle 2s -out starts.json
go run ./benchmarks/run -scenes list,grid,document,motion,text_zoom,unicode,stream,reorder,glass -calm 14 -runs 5 -frames 400 -idle 1s -out frames.json
```

Windows open while it runs, for about half an hour. The engines take turns, so other work weighs on all four alike, and the results name the load of every run. `-calm 14` waits up to five minutes before a run for the load average to fall below 14. Leave the Mac alone while it measures: times and frames a second suffer from other work, instructions and memory hardly do. Never put the times of two different runs beside each other.

The moving scenes of zrowui are written with `ViewBuilder`, the two lists with `virtual_list_kept`, the counter with a normal `View`. `bun run gen:compare <folder> <version>` in the repository of the site turns the two files into its table.
