# Seismic stations & waveforms

*Geophysics → Seismology → Seismic stations & waveforms…* — the green **?** at the bottom of the dialog
opens this page. For a worked example, step by step, see the [tutorial](84b-seisstations-tutorial.md).

The dialog searches a seismological data centre for **stations** and their **channels**, plots the
stations on the map, and downloads the **waveforms** (the recorded samples) of the channels you pick
into the X,Y plot tool. It speaks the international **FDSN web services** standard
(`fdsnws/station` and `fdsnws/dataselect`), so the same dialog reaches EarthScope (the former IRIS DMC)
and the European, Japanese and Californian data centres alike. The work is done by GMT.jl's
`fdsn_stations` and `fdsn_waveforms`, a port of MathWorks' *MATLAB Tools for EarthScope*; the
miniSEED and SAC data are decoded by GMT.jl's own readers, the same ones `gmtread` uses for these files.

![The Seismic stations & waveforms dialog](assets/seis_dialog.png)

## Data centre

The FDSN node to ask. The list holds the common ones:

| Name | Data centre |
|---|---|
| earthscope | EarthScope Consortium (USA), the former IRIS DMC — the default |
| geofon | GFZ Potsdam (Germany) |
| orfeus | ORFEUS (Europe) |
| resif | RESIF (France) |
| ingv | INGV (Italy) |
| ethz | ETH Zürich (Switzerland) |
| bgr | BGR (Germany) |
| ncedc | Northern California Earthquake Data Center |
| scedc | Southern California Earthquake Data Center |
| raspishake | Raspberry Shake citizen network |

Any other FDSN node is reached by typing its base address in the box (for example
`https://my.node.org`).

## Codes

A seismic channel is named by four **SEED codes**, written `NETWORK.STATION.LOCATION.CHANNEL`
(`IU.ANMO.00.BHZ`):

- **Network** — two characters, the operator's network (`IU` = the Global Seismographic Network, `US` =
  the US National Network, `GE` = GEOFON).
- **Station** — up to five characters (`ANMO` = Albuquerque, New Mexico).
- **Location** — two characters telling apart several instruments at one station (`00`, `10`). Many
  stations leave it blank: type `--` to ask for a blank location.
- **Channel** — three characters: the band (`B` broadband ~20–80 samples/s, `H` high broadband ≥ 80,
  `L` long period 1 sample/s), the instrument (`H` seismometer, `N` accelerometer) and the component
  (`Z` vertical, `N`/`E` or `1`/`2` horizontal). `BHZ` is the broadband vertical.

Every box accepts the FDSN forms: wildcards `*` and `?` (`BH?` = the three broadband components),
comma lists (`IU,US`), and exclusions with a leading minus (`BH?,-BH1`). An **empty** box means *any*.
An empty Channel box returns every channel of every station found — often a very long list.

## Start and End (UTC)

The time window, in UTC, as `yyyy-mm-dd hh:mm:ss` (or just `yyyy-mm-dd`). It plays two roles:

- **Find stations** lists only the channels operating during the window (metadata epochs that overlap
  it). A station closed in 2020 does not appear for a window in 2025.
- **Fetch waveforms** downloads the samples of that window. Keep it short: one hour of a 40 Hz channel
  is 144 000 samples.

The dialog opens on a 10-minute window yesterday, which every working station has data for.

## Region

The geographic box searched, as West, East, South and North limits in degrees. It opens filled with the
part of the map the window is showing — the view, cut to the map's own edges, never the empty margin
around it; **From the view** refills it after you pan or zoom. Leave the four boxes empty to search the
whole world. Whatever the region, nothing is drawn outside the map: a station beyond its edges is
listed in the table but not plotted.

## Find stations

Asks the data centre for the channels matching the codes, the window and the region. Then:

- The **stations** are plotted on the map as red inverted triangles, in one row of Scene Objects named
  *Seismic stations (data centre)*. Hovering a triangle shows the station and its channels; the row's
  *Show data table* lists network, station, position, elevation and channels. Like any symbol layer it
  can be restyled or removed from its row. Each search adds a new row.
- The **channels** are listed in the table of the dialog, one row per metadata epoch: network, station,
  location, channel, position, sample rate and the epoch's start and end (empty end = still running).
  One channel may appear twice when its instrument changed.

In a window with no map yet, a Base Map is laid first, framed to where the stations are.

## Fetch waveforms

Downloads the samples of the **selected** rows of the table (click, Ctrl+click, Shift+click) over the
time window, and draws them in the **X,Y plot** tool: one series per channel, time on X as calendar
time (UTC). When an X,Y plot is already open the traces go to a **new page** of it. A channel with a gap
gives one series per continuous piece.

The values are the **raw counts** the digitizer recorded — no instrument correction is applied. To turn
counts into ground velocity you need the channel's instrument response (see
[In the console](#In-the-console)).

**Format** — how the data centre sends the samples: **miniSEED** (the standard archive format) or
**SAC** (a .zip of SAC files). The traces drawn are the same either way; the choice matters only for the
files kept.

**Keep the files** — also save the downloaded data, in a folder you are asked for when you press Fetch:
one `NET.STA.LOC.CHA.mseed` file per selected row (a `?` or `*` of the codes becomes `_` in the name), or
each SAC file of the .zip under the name the data centre gave it. An existing file is never overwritten;
a numbered name is used instead.

A channel the data centre has no samples for is reported in the dialog's log. If none of the selected
channels has data, the dialog says so in a message box.

## Closing

Closing the dialog (the X, minimise or Esc) **parks** it in the window's Scene Objects with its fields and
its table intact: double-click its row to bring it back, or use the row's *Delete* to end it.

## In the console

The same functions are at hand in the window's **Julia Console**, with options the dialog does not show:

- `fdsn_stations(network=…, station=…, level="station" | "channel" | "network" | "response", region=(W,E,S,N), circle=(lon, lat, maxradius), service=…)`
  — station metadata as a GMTdataset (longitude, latitude first, so `plot` draws it on a map);
- `fdsn_stations(…, level="response", format="sacpz" | "resp" | "xml")` — the instrument response as
  text (SAC poles and zeros, RESP, or StationXML);
- `fdsn_waveforms(network=…, station=…, location=…, channel=…, starttime=…, endtime=…, format=…, save=folder)`
  — the traces, a vector of GMTdatasets (time, counts), each with its id in `header` and its metadata
  in `attrib`;
- `gmtread(file)` — reads miniSEED (`.mseed`, `.miniseed`, `.msd`) and SAC (`.sac`) files from disk,
  also gzipped (`.gz`) or zipped (`.zip`, every seismogram inside it). A file with any other name is
  recognized by its header; `mseed=true` or `sac=true` forces the format.

Each function's help (`?fdsn_waveforms`, …) lists all its options.
