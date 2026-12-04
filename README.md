# mfscli-c

MooseFS monitoring in one small static C binary: the `mfscli` command line tool, a built-in web GUI and a metrics exporter, with no Python, no CGI and no runtime.

mfscli-c is an **independent, unofficial** reimplementation of the MooseFS `mfscli`/`mfsgui` tools (by way of an earlier Go port, mfscli-go). It is not affiliated with, nor endorsed by, the MooseFS authors. MooseFS is a trademark of its respective owner.

Tested against MooseFS 4.x masters (4.58 and 4.59).

## Download

A prebuilt static binary for Linux x86-64 (`mfscli-linux-amd64`, about 0.5 MB, with `SHA256SUMS`) is attached to each [GitHub release](https://github.com/maxlivi/mfscli-c/releases); it is also on the home page.

## Build

```
make            # static, stripped binary with musl-gcc (~0.5 MB)
make CC=gcc LDFLAGS=-s   # dynamic build with the system compiler
make debug      # gcc with ASan/UBSan
```

On Debian/Ubuntu `musl-gcc` comes from the `musl-tools` package (`./setup-musl.sh` installs it). The web GUI files (`gui_index.html` and the two fonts) are embedded in `assets.c`; after changing them run `make assets` (needs python3).

## Usage

```
mfscli -H mfsmaster -SIG          # cluster summary
mfscli -SHE ; mfscli -SCS         # health summary, chunkservers
mfscli -j -SIG | jq .             # JSON
mfscli --check                    # one-line verdict, exit code 0/1/2 (Nagios style)
mfscli --serve :9425              # web GUI on http://host:9425/
mfscli --export influx            # InfluxDB line protocol for Telegraf
mfscli --fileinfo /data/big.bin   # chunks and on-disk paths of a file, no mount needed
mfscli --findfile 'picture_22*'   # find a file by name in the whole MFS tree
```

`mfscli -h` prints the full help. Output is a framed table on a terminal, or tab-separated lines when piped or with `-p`, like the original tool.

Extras compared with the stock tools: `-SHE` health summary, `--check`, JSON output, client-side charts in the web GUI, `--export influx`, `--fileinfo`, `--findfile`, `--riskfiles`/`--csfiles`.

## License

GNU General Public License, version 2 only (see `LICENSE`). This program is derived from the MooseFS tools, Copyright (C) 2026 Jakub Kruszona-Zawadzki, Saglabs SA; `MFSCommunication.h` is taken unchanged from MooseFS.

The embedded JetBrains Mono fonts are Copyright 2020 The JetBrains Mono Project Authors and are licensed under the SIL Open Font License 1.1 (see `OFL-1.1.txt`).

Home page: https://www.bollati.info/mfscli/

Source code and bug reports: https://github.com/maxlivi/mfscli-c (please open an issue)
