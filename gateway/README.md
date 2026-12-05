# vseismo gateway

Docker Compose stack that turns the station's HTTP API into a standard SeedLink stream and keeps a miniSEED archive. It runs on any small amd64 or arm64 Linux box with Docker; the reference setup is a fanless mini PC on Debian 13. The bridge always opens the connection to the station; the station never connects out.

There are two ways to get the stream to the outside:

| Mode | Services | Who connects to what |
|---|---|---|
| Gateway (default) | `bridge`, `ringserver`, `sds-prune`, `helicorder`, `helicorder-web` | Clients connect to this host's SeedLink port, through a router port forward if they're on the internet |
| Relay (`COMPOSE_PROFILES=relay`) | the above plus `slink2dali`, `autossh` | This host tunnels out to a VPS (see [`../examples/`](../examples/README.md)), and clients connect there. Nothing on the internet connects in |

```
station 192.168.1.50 ──HTTP pull──► bridge ──DataLink──► ringserver ──SeedLink :18000──► LAN viewers
  /api/wave, order=oldest           journal              512 MB ring                     public clients (gateway mode)
                                    miniSEED 2           SDS archive
                                                              │ relay mode only
                                                              ▼
                                                         slink2dali ──DataLink── autossh ══SSH out══► relay (relay.example.org)
```

| Service | Image | Job |
|---|---|---|
| `bridge` | built from `bridge/` | Polls `/api/wave`, journals raw replies, packs 512-byte Steim2 miniSEED 2 records, writes them to ringserver with acknowledgement |
| `ringserver` | `earthscope/ringserver:4.5.6` | Ring buffer on disk, SDS archive of every record, SeedLink v3 and v4 on port 18000 |
| `sds-prune` | `busybox:1.37.0` | Once a day, deletes SDS day files older than `SDS_KEEP_DAYS` (365 by default, about 10 GB). 0 keeps everything |
| `helicorder` | built from `helicorder/` | Every 10 minutes, draws 24 h seismic helicorders and the mains frequency chart. Hourly, also draws long-window mains phase and stability. No network |
| `helicorder-web` | `busybox:1.37.0` | Serves the helicorder images and page on `LAN_ADDR:8088`, read-only |
| `slink2dali` | built from `slink2dali/` (EarthScope v0.8) | Relay mode: reads local SeedLink, writes the relay's DataLink through the tunnel, resumes from its state file |
| `autossh` | built from `autossh/` | Relay mode: keeps the SSH tunnel to the relay up. The key may open only that one forward |

## How the data stays complete

- The station keeps 44 minutes of samples (22 on a board where the larger ring doesn't fit, see `ring_len` in `/api/acq`). The bridge persists, per channel, the first seq not yet in an acknowledged record (`data/bridge/state.json`). After a restart it fetches from there and drops what was already sent: nothing is lost and nothing is duplicated, provided it's back within that window.
- A station reboot shows as a new `boot` id. The bridge sends what it holds and starts again from seq 0.
- Samples that left the station's ring before the bridge read them are counted in `vseismo_gap_samples_total`. miniSEED readers see the gap as a gap.
- If ringserver is down, packed records wait in memory and the cursor doesn't move. The 512 MB ring holds about three weeks: a SeedLink client that was cut off (a public collector in gateway mode, slink2dali in relay mode) resumes from where it stopped.
- Relay mode: on first contact slink2dali asks for new data only. The relay starts at that moment, and the local archive keeps everything from before.

## Records

One record never mixes time quality, epoch (a station restart moves the time grid) or flags. A partial record is sent after `FLUSH_S` (10 s), which bounds the latency.

| Station | miniSEED 2 header |
|---|---|
| Flag bit 0, gap (input held) | Data quality bit 4, missing/padded |
| Flag bit 1, CRC (input held) | Data quality bit 5, telemetry sync error |
| Flag bit 2, filter settling | Data quality bit 6, filter may be charging |
| Flag bit 3, clip | Data quality bit 1, digitizer clipping |
| `tq` `pps` | I/O bit 5, clock locked. Blockette 1001 timing quality 100 |
| `tq` `ntp` | Timing quality 70 |
| `tq` `rtc` | Data quality bit 7, time tag questionable. Timing quality 20 |
| `tq` `none` | Not archived. Counted in `vseismo_untimed_samples_total` |
| Flag bit 4 or 5, bench input on CH0 or CH1 (`mux` short or test signal) | Activity bit 0, calibration signals present, on that channel's records only |

Bench tests are archived and streamed, but marked: receivers that honour the calibration bit skip them. A record never mixes bench and real samples.

## Install

On a Debian (or similar) box with Docker and the compose plugin:

```sh
git clone https://github.com/vpatoka/esp32seismo.git && cd esp32seismo/gateway
cp .env.example .env      # edit: DATA_ROOT, LAN_ADDR, VSEISMO_URL, SEED codes; leave COMPOSE_PROFILES empty
D=$(grep ^DATA_ROOT .env | cut -d= -f2)
sudo mkdir -p "$D"/ring "$D"/sds "$D"/bridge "$D"/helicorder
sudo chown -R 10000:10000 "$D"
docker compose up -d --build
```

Your user must be in the `docker` group (`sudo usermod -aG docker $USER`, then log in again). Without it, `docker compose` stops with `permission denied while trying to connect to the docker API at unix:///var/run/docker.sock`.

The bridge image runs its unit tests while it builds, so a broken build never starts. After a change to `RingSize` in `ringserver/ring.conf`, ringserver rebuilds the ring on its next start and carries over the packets that fit.

To publish SeedLink, forward TCP 18000 on the router to `LAN_ADDR:18000`. Only SeedLink listens there (no DataLink, no HTTP), and only the bridge may write. Once you know the receiving network's collector addresses, limit the forward to them. A box that's reachable from the internet is better on its own router interface or VLAN, with access only to the station's port 80.

### Relay mode

If nothing may connect into your network, set `COMPOSE_PROFILES=relay` and the `RELAY_*` values in `.env`: the stack then also tunnels the stream out to a VPS that serves it. [`../examples/qnap-relay/`](../examples/qnap-relay/README.md) walks through it on a NAS, and [`../examples/vps-relay/`](../examples/vps-relay/README.md) sets up the VPS end.

## Check

```sh
docker compose ps
docker compose logs -f bridge
curl -s http://192.168.1.20:9108/metrics
ls "$D"/sds/$(date +%Y)/XX/VSEIS/
```

Live view on any LAN machine: Swarm, or ObsPy `seedlink` client, at `192.168.1.20:18000`, station `XX.VSEIS`.

### A first start

On a 4-core Atom x5-Z8350 with 4 GB and eMMC (a fanless mini PC on Debian 13), the first `docker compose up -d --build` took about 90 s: 14 s pulling `ringserver` and `busybox`, 70 s building the bridge (base image 19 s, pymseed 16 s, tests 3 s, export 24 s). Later starts take seconds.

```
$ docker compose up -d --build
 ✔ Image earthscope/ringserver:4.5.6 Pulled
 ✔ Image busybox:1.37.0              Pulled
 => [7/7] RUN PYTHONDONTWRITEBYTECODE=1 python -m unittest -q test_bridge     3.3s
 ✔ Image vseismo/bridge:local        Built
 ✔ Network vseismo_seismo            Created
 ✔ Container vseismo-sds-prune-1     Started
 ✔ Container vseismo-ringserver-1    Started
 ✔ Container vseismo-bridge-1        Started

$ docker compose logs bridge ringserver
ringserver-1  | ... - ringserver version: 4.5.6
ringserver-1  | ... - Creating new ring packet buffer file
ringserver-1  | ... -    ringsize: 536870912 (512.0 MiB), pktsize: 632 (512 payload)
ringserver-1  | ... -    server ID: vseismo gateway
ringserver-1  | ... - Listening for connections on port 18000 (IPv4: SeedLink)
ringserver-1  | ... - Listening for connections on port 16000 (IPv4: DataLink)
bridge-1      | ... INFO bridge: bridge: http://192.168.1.50 -> ringserver:16000 as XX_VSEIS_00_EHZ/MSEED,XX_VSEIS_00_EH1/MSEED, since seq 0 (boot None)

$ curl -s http://192.168.1.20:9108/metrics | grep -E 'records_sent|gap|pending'
vseismo_station_pending 0
```

That last output is from a station whose acquisition wasn't running yet: the bridge is up and polling, but there are no samples, so there are no record counters yet. Once the station streams, `vseismo_records_sent_total` appears and grows by about one record per channel every few seconds, a DataLink `Client connected` line from the bridge shows in the ringserver log, and day files appear under `$D/sds/`. If `pending` stays above 0, the bridge is still catching up on the station's backlog.

## Updating

Pull, see what changed, and act only on that:

```sh
cd esp32seismo
git status --short                  # should be empty: .env and data are gitignored
old=$(git rev-parse HEAD)
git pull
git diff --stat "$old" HEAD
```

| Changed | On the gateway |
|---|---|
| `gateway/bridge/` | `docker compose up -d --build bridge` |
| `gateway/helicorder/` | `docker compose up -d --build helicorder` |
| `gateway/ringserver/ring.conf` | `docker compose restart ringserver` |
| `gateway/compose.yaml`, or your `.env` | `docker compose up -d` |
| `gateway/slink2dali/`, `gateway/autossh/` | relay mode only: `docker compose up -d --build` |
| `tools/stationxml/` | `docker build -t vseismo/stationxml tools/stationxml` if you generate StationXML here; the stack is untouched |
| `main/`, `hardware/`, `doc/`, `examples/` | nothing: firmware goes to the station, not here |

Run the `docker compose` lines from `gateway/`. When several rows match, `docker compose up -d --build` covers all of them except `ring.conf`.

`up -d` only recreates containers whose image or compose settings changed. `ring.conf` is a bind mount, so compose doesn't see edits to it: restart ringserver yourself. A changed `RingSize` makes it rebuild the ring and carry over the packets that fit.

Short restarts lose nothing. On SIGTERM the bridge flushes its open records (30 s grace), and on start it resumes from its saved seq, while the station keeps 22 to 44 minutes of samples. While ringserver restarts, the bridge holds its records and retries; SeedLink clients reconnect by themselves.

After an update:

```sh
docker compose ps                                   # all Up, bridge (healthy)
docker compose logs --since 5m bridge ringserver
curl -s http://192.168.1.20:9108/metrics | grep -E 'records_sent|gap_samples|outbox|pending'
```

`gap_samples_total` should not grow, and `outbox_records` should go back to 0.

To roll back, `git checkout "$old"` (or `git revert` the commit) and repeat the same action. Builds leave old image layers behind, which add up on a small eMMC: `docker image prune` removes the unused ones.

## Helicorder (`:8088`)

`http://LAN_ADDR:8088/` shows the last 24 hours of each channel the way a drum recorder or WinSDR does: one line per hour, UTC on the left with local time (`HELI_TZ`) under it, minute marks along the top, gaps left blank, and the largest value of the window with its time in the footer.

- Read from the SDS archive every `HELI_INTERVAL_S` (600 s), so it shows what the archive holds, gaps included. It never talks to the station or ringserver.
- Mean removed and a 2-pole 0.5 Hz high-pass (`HELI_HIGHPASS_HZ`, 0 for raw counts) against drift. The filter runs over each continuous stretch with 5 minutes of lead-in, so it doesn't restart at every hour.
- The vertical scale follows the typical 2 s peak of the window, so a quiet day still shows its noise and one event doesn't flatten the rest. Swings beyond two line spacings are clipped.
- Amplitudes are counts. Velocity needs each geophone's measured response (see `tools/stationxml`).
- Each image and the page are written to a temporary name and renamed, so a browser never gets a half-written file. The page reloads every 5 minutes.
- `HELI_TITLE` adds a line to the footer; it stays in `.env`.

The page also shows `mains.png`, the last 24 hours of mains frequency from the bridge's per-second CSVs (see "Mains frequency archive"): the deviation from 60 Hz in mHz as 1 s values with their 60 s mean over a zero line, and the time error under it, on the same UTC and local time axis. Gaps longer than 5 s stay blank, and the footer gives the mean, minimum and maximum frequency and how much of the window the archive covers. The chart appears once the archive has rows; until then the page shows the seismic channels only.

Two more charts use a rolling window of up to 30 days and refresh hourly, independently of the 24 h chart:

- `mains_phase.png`: the recorded grid time error in seconds versus Modified Julian Date (UTC). Positive means the mains clock is ahead. The red trace uses the first recorded phase in each complete UTC minute. Missing or duplicate seconds and detectable anchor changes leave breaks. Phase is relative to the station's anchor, not an absolute offset. Older whole-cycle records can drift, and the CSV doesn't identify every reset or record which firmware generated each row.
- `mains_mdev.png`: overlapping modified Allan deviation (MDEV) of the fractional frequency `(freq_hz - 60) / 60`, using complete 60 s means of corrected GPS PPS records. Averaging times double from 60 s. No term spans a missing or excluded minute, and a point needs at least 10 valid overlapping terms. The table shows their counts, not the number of independent estimates or a confidence interval. The chart appears once enough suitable data has accumulated.

On the reference box (Atom x5-Z8350) check one pass before relying on the interval: `docker compose logs helicorder` prints the seconds per channel and per mains history refresh. On a desktop CPU a 24 h channel at 100 SPS takes about 1.5 s. The first long-window pass reads all available days; later passes reuse completed-day minute summaries in memory and reread the current UTC day.

## Mains frequency archive

With the counting build on the station (`mains=1`), the bridge also pulls `/api/mains` every `MAINS_POLL_S` (10 s) and writes one row per second to `DATA_ROOT/bridge/mains/YYYY-MM-DD.csv`, split by the row's UTC day:

```
utc,freq_hz,fit_points,fit_rms_us,edges,time_error_ms,corrected,time_quality
2026-11-30T00:53:20Z,60.001234,60,12.80,61,-16.667,1,ntp
```

- One row per reference second, labelled with the UTC second its window starts; a second the station couldn't fit, or a stretch the bridge missed, is simply absent. `vseismo_mains_gap_records_total` counts seconds that left the station's 34-minute ring before the bridge read them.
- `freq_hz` to 1 µHz (one value is good to about 0.3 mHz), `time_error_ms` to 1 µs, empty before the station's mains clock is anchored, `corrected` 1 when the frequency is in reference seconds, `time_quality` the timestamp source (`pps`, `ntp`, `rtc`). Firmware with the phase method (the station's flag bit 1) gives a time error that no longer moves in whole cycles or loses them; older rows count whole cycles and drift low by any crossing the counter missed.
- A day's file is gzipped once rows for a later day arrive. About 1 MB a day gzipped; `MAINS_KEEP_DAYS=0` (the default) keeps everything.
- Firmware without `/api/mains`, or with `mains=0`, is simply skipped.

For a contribution to an open grid-frequency database, these files are close to ready: UTC timestamps at 1 s, the frequency, and per-row fit quality. Add a short note on the method (a least-squares fit of about 60 comparator edges per second, counted through a 12.5 µs hardware filter and a 14 ms lockout), the timing reference (DS3231 disciplined from SNTP, or GPS PPS), the location to the precision you want to publish, and a licence.

## Metrics (`:9108/metrics`)

| Metric | Meaning |
|---|---|
| `vseismo_samples_total`, `vseismo_records_sent_total` | Samples taken in, records acknowledged by ringserver |
| `vseismo_last_sample_age_seconds` | How far behind real time the newest sample is |
| `vseismo_station_pending` | Samples the station still holds for us. Above 0 only while catching up |
| `vseismo_gap_samples_total`, `vseismo_untimed_samples_total` | Samples lost to the ring, samples without wall-clock time |
| `vseismo_station_reboots_total`, `vseismo_poll_errors_total`, `vseismo_datalink_errors_total` | Faults |
| `vseismo_outbox_records` | Records waiting for ringserver |
| `vseismo_time_quality_percent` | 100 pps, 70 ntp, 20 rtc |
| `vseismo_station_*` | From `/api/status` every 60 s: RSSI, WiFi disconnects, lowest internal RAM, rate fit sigma, ADC ppm, SNTP age, slew |
| `vseismo_mains_records_total`, `vseismo_mains_gap_records_total`, `vseismo_mains_archive_up` | Mains seconds archived, seconds lost to the station's ring, whether the last `/api/mains` poll worked |

## Files

| Path under `DATA_ROOT` | Contents |
|---|---|
| `sds/` | miniSEED archive, pruned after `SDS_KEEP_DAYS`, `YYYY/NET/STA/CHAN.D/NET.STA.LOC.CHAN.D.YYYY.DOY`. Readable by ObsPy, SeisComP, any FDSN tool |
| `bridge/journal/` | Every raw `/api/wave` reply, one NDJSON file per UTC day, gzipped at rollover, kept `JOURNAL_DAYS` |
| `bridge/state.json` | Station boot id and per-channel cursor |
| `bridge/mains/` | Mains frequency, one CSV per UTC day (`YYYY-MM-DD.csv`, gzipped once a later day starts), and its own `state.json` cursor. Kept `MAINS_KEEP_DAYS` (0 = forever) |
| `ring/` | ringserver packet buffer (512 MB) |
| `helicorder/` | One PNG per channel (`NET.STA.LOC.CHAN.png`), `mains.png` and `index.html` refreshed every `HELI_INTERVAL_S`; `mains_phase.png` and `mains_mdev.png` refreshed hourly when data permits |
| `slink2dali/` | Relay mode: its SeedLink state file |
| `ssh/` | Relay mode: tunnel key and the relay's host key |

## Codes

`XX` is the FDSN test network code. Keep it until a receiving network assigns one, then change `SEED_NET` and the station's `network` setting together. `EH1` becomes `EHN` or `EHE` once the horizontal geophone's azimuth is measured.

---

Part of [esp32seismo](https://github.com/vpatoka/esp32seismo) by Vlad Patoka, VE3VPT ([www.patoka.ca](https://www.patoka.ca)).
