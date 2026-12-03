# Tutorial: Seismic stations & waveforms

*Geophysics → Seismology → Seismic stations & waveforms…* — a worked example. Every control of the
dialog is explained on its [help page](84-seisstations.md), which the green **?** of the dialog opens.

On 29 July 2025 a magnitude 8.8 earthquake broke off the Kamchatka Peninsula. Its waves crossed the
whole planet, and every broadband seismometer on Earth recorded them. In this tutorial we find the
seismic stations of the US Southwest, and fetch what the station at Albuquerque, New Mexico, recorded
that night.

The event, as the USGS earthquake catalogue gives it:

| | |
|---|---|
| Magnitude | 8.8 (Mww) |
| Origin time | 2025-07-29 23:24:52 UTC |
| Epicentre | 52.49° N, 160.24° E |
| Depth | 35 km |

## 1. A map

Any map will do: the stations are searched inside the area the window shows. In the window's
**Julia Console**:

```julia
G = gmtread("@earth_relief_01m", region=(-112, -100, 30, 40))
iview(G)
```

This is the relief of Arizona, New Mexico, Colorado and West Texas, at 1 arc minute. An empty window
works too: the dialog then lays a Base Map of its own, framed to the stations it finds.

## 2. Find the stations

Open *Geophysics → Seismology → Seismic stations & waveforms…*. The Region boxes are already filled with
the area on screen. Fill in:

| Box | Value | Why |
|---|---|---|
| Data centre | earthscope | the US networks are archived there |
| Network | `IU,US` | the Global Seismographic Network and the US National Network |
| Station, Location | *(empty)* | any |
| Channel | `BHZ` | broadband, vertical component |
| Start (UTC) | `2025-07-29 23:20:00` | a few minutes before the earthquake |
| End (UTC) | `2025-07-30 00:20:00` | one hour later |

Press **Find stations**. Six stations come back, with nine channel epochs: ANMO and TUC have more than
one location code — seismometers side by side, `00` and `10` at ANMO, `00`, `10` and `60` at TUC.

![The dialog after Find stations](assets/seis_dialog.png)

The stations are plotted on the map as red triangles, in one row of Scene Objects, *Seismic stations
(earthscope)*. Hover a triangle to see its name and channels. The region is the part of the MAP on
screen — here the whole relief, -112/-100/30/40 — never the empty margin around it, so every station
found lies on the map.

![The stations of the IU and US networks over the relief](assets/seis_stations_map.png)

## 3. Fetch a waveform

In the table, click the row **IU ANMO 00 BHZ** — the Albuquerque Seismological Laboratory, where the
Global Seismographic Network is run from — and press **Fetch waveforms**. One hour at 40 samples per
second, 144 000 samples, opens in the X,Y plot tool:

![IU.ANMO.00.BHZ, one hour from 23:20 UTC](assets/seis_anmo_bhz.png)

What the trace shows:

- **Until 23:35:32 UTC** — the background noise of the station.
- **23:35:32** — the **P wave** arrives: the first sample that stands out of the noise by ten times its
  standard deviation. It left Kamchatka 10 min 40 s earlier, and travelled through the mantle the
  64.95° of arc (about 7 200 km) from the epicentre to Albuquerque.
- **Around 23:58** — the largest motion of the hour (663 929 counts away from the pre-event level): the
  **surface waves**, which travel along the crust, more slowly than the body waves, and carry most of
  the energy at that distance.

The values are **counts**, the raw output of the digitizer. To turn them into ground velocity in m/s
the instrument response is needed (see [In the console](#In-the-console)).

## 4. All three components

Select the rows of the other components as well — rerun *Find stations* with Channel `BH?`, then
Ctrl+click **BH1**, **BH2** and **BHZ** of ANMO 00 — and press **Fetch waveforms** again. They go to a
new page of the same X,Y plot, one series each. `BH1` and `BH2` are the two horizontal components of the
station (`1` and `2` instead of `N` and `E` because the sensor is not aligned exactly north and east;
the station metadata give their azimuth).

## 5. Keep the data

Tick **Keep the files** before pressing Fetch, and choose a folder when asked. With Format **miniSEED**,
one file per selected row is written, `IU.ANMO.00.BHZ.mseed`; with **SAC**, the files the data centre
sends, named after the channel and the window start (`IU.ANMO.00.BHZ.2025.210.232000.1.SAC` — day 210 of
2025 is 29 July). Both formats are read by most seismology software, and by GMT.jl's `read_mseed` and
`read_sac`.

## 6. Other data centres

The same steps work on the other FDSN nodes. For the same earthquake recorded in Europe, set Data centre
`geofon`, Network `GE`, Station `PSZ` (Piszkéstető, Hungary), Channel `BHZ`, and fetch the same window.

## In the console

Everything above is also a few lines in the window's **Julia Console** (GMT.jl functions):

```julia
# the channels of ANMO in the window, as a GMTdataset (lon, lat, ...)
C = fdsn_stations(network="IU", station="ANMO", location="00", channel="BH?",
                  starttime="2025-07-29 23:20:00", endtime="2025-07-30 00:20:00", level="channel")

# the three components, kept as a miniSEED file in a folder of your choice
D = fdsn_waveforms(network="IU", station="ANMO", location="00", channel="BH?",
                   starttime="2025-07-29 23:20:00", endtime="2025-07-30 00:20:00",
                   save="C:/data/kamchatka")
[d.header for d in D]            # "IU.ANMO.00.BH1", "IU.ANMO.00.BH2", "IU.ANMO.00.BHZ"

# a GMT figure of the vertical component (the time column is read as calendar time)
plot(D[3], figsize=(16, 5), title="IU.ANMO.00.BHZ", show=true)
```

![The vertical component plotted by GMT](assets/seis_gmt_plot.png)

The instrument response, to correct the counts, comes as text:

```julia
pz = fdsn_stations(network="IU", station="ANMO", location="00", channel="BHZ",
                   starttime="2025-07-29", endtime="2025-07-30", level="response", format="sacpz")
```

And the files kept earlier are read back with:

```julia
M = read_mseed("C:/data/kamchatka/IU.ANMO.00.BH_.mseed")    # the BH? request: '?' became '_'
S = read_sac("C:/data/kamchatka/IU.ANMO.00.BHZ.2025.210.232000.1.SAC")
S.attrib["stla"], S.attrib["stlo"]                          # every SAC header variable is in attrib
```
