<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->
<!-- Copyright (c) 2026 cu113 -->

# MDC1200 data operated squelch

Data operated squelch (DOS) silences the speaker while an MDC1200 data burst plays on FM receive. The listener hears
a short chirp as the burst starts, then nothing until it ends. Version 1 has no MDC1200 demodulator: it recognizes a
burst by its sound alone and does not read the caller's ID.

Code: `core/mdc/mdc_dos.c` (the detector, host tested), `core/mdc/mdc_dos_rx.c` (the receive path and the mute), the
`mdc_dos_poll` and `outputs` parts of `core/radio/radio_sm.c`. Switch: `CONFIG_MDC_DOS` ([build-config.md](../build-config.md)).
Tests: `tests/host/mdcDosTest.c`, `test_mdc_dos` in `tests/host/aprsRadioTest.c`.

## 1. Sources

Written from public prose descriptions only, per [CLEANROOM.md](../CLEANROOM.md). No MDC1200 decoder source was read.

| Fact | Source |
| --- | --- |
| 1200 baud, MSK on 1200 and 1800 Hz | [batlabs.com/mdc1200.html](https://batlabs.com/mdc1200.html) |
| Each bit is sent as its exclusive or with the bit before (differential), so a tone says whether the bit changed | same |
| A PTT ID takes about 173 ms on the air. A packet carries 32 information bits, then check bits | same |
| A burst is FM audio, any channel width; unit IDs are four hex digits | [sigidwiki.com/wiki/MDC1200](https://sigidwiki.com/wiki/MDC1200) |

Not yet confirmed from a public source: the sync word's value, the preamble's length, and the exact packet length.
Version 1 needs none of them.

## 2. Signal

MSK's tone changes every bit with continuous phase. Its spectrum is one lobe centered at 1500 Hz, about 1800 Hz wide,
not two lines at the tones. Most of its energy lies between 1000 and 2000 Hz. Speech puts most of its energy below
1 kHz.

## 3. Detector

The detector takes received FM audio at 8 kHz in 5 ms blocks of 40 samples. Integer only, no RTOS.

Band pass: three resonators 400 Hz wide at 1200, 1500 and 1800 Hz, summed. Each block measures:

- **R**, the band's energy over the block's energy. MSK reads about 2.4 (the band's gain), speech mostly under 0.5.
- **Zero crossing intervals** of the band signal, interpolated between samples. Intervals of 1.9 to 2.5 samples count
  as short (1600 to 2100 Hz, MSK's 1800 Hz), 3.0 to 3.7 as long (1080 to 1330 Hz, its 1200 Hz). MSK alternates, so
  both classes appear. A whistle or a sweep is one frequency at a time, which lands in one class or in the dead zone
  between them.

A Goertzel bin per tone does not work. Over 5 ms it sums one tone's short stretches at different phases, and they
cancel: in half the blocks of a burst it read under 0.6 of a pure tone's power.

States:

| State | Speaker | Leaves when |
| --- | --- | --- |
| Idle | plays | `trig_blocks` blocks in a row with R over `release`, and over the run: R over `trig`, short and long each at least `balance` of all intervals, both together at least `inclass`. Goes to Muted |
| Muted | silent | a block falls under `release` or under `hold_inclass` in class (Hang). Or the mute reaches `cap` (Holdoff) |
| Hang | silent | `hang` passes with no strong block (Idle). A strong block returns it to Muted |
| Holdoff | plays | the band goes quiet (Idle): a stuck carrier of MSK can't keep the speaker silent |
| Lockout | plays | the squelch closes |

A mute shorter than `min_burst` (from trigger to the last strong block), or one the cap ended, counts as false.
`lockout_count` false mutes within `lockout` disarm the detector until the squelch closes. A squelch close always
returns to Idle.

| Parameter | Value | Why |
| --- | --- | --- |
| Block | 5 ms | the trigger's time step |
| `trig_blocks` | 3 (15 ms) | the chirp length; shorter falses more on speech |
| `trig` | R 1.8 | MSK reads 2.3 to 2.5 |
| `release` | R 1.6 | at 1.2, noise after a burst held the mute past the hang in the tests |
| `balance` | 12 % | MSK's rarer class, 5th percentile over 15 ms |
| `inclass` | 60 % | MSK puts about 70 % or more in the two classes |
| `hold_inclass` | 50 % | a burst holds; noise in the band does not |
| `hang` | 40 ms | does not clip a syllable after a pre-ID, bridges a double packet |
| `cap` | 600 ms | nothing mutes longer |
| `min_burst` | 60 ms | a real burst is over 100 ms |
| `lockout_count`, `lockout` | 3 in 2 s | repeated false mutes stop |
| `min_energy` | about -42 dBFS rms | too quiet to judge |

Every value is a starting value, set on generated bursts. On-air tuning may change them.

### 3.1 What the host tests show

- 864 generated bursts (single and double packet, peak 0.03 to 0.7 of full scale, tilt of plus or minus 3.5 dB between
  the tones, 2 % tone error, noise 23 dB and 11 dB under, start swept across a block): every one mutes once with no
  gap and unmutes within 80 ms of its end. The worst trigger lag is 25.6 ms, 16.5 ms without the 11 dB noise.
- The test speech (`tests/data/voice`, both sets, at x0.25, x1 and x3 clipped): no mute.
- Whistles at 1000, 1200, 1500, 1800 and 2000 Hz, sweeps 800 to 2400 Hz over 0.1 to 2 s, white noise: no mute.

Without a confirm step, a false trigger lasts as long as the audio stays MSK-like, plus the hang. Another 1200 baud
MSK or FSK signal on the channel will mute.

## 4. On the radio

The detector reads the board's FM receive audio through `board.afsk`'s receive path (`hal_afsk.h`), the one APRS
receive uses. It needs `rx_rate_hz` 8000. A board whose path routes its speaker through the same chip that copies the
audio (the APRS listen route) keeps the copy running while `audio(false)` closes the speaker. That call is the mute.

The radio core runs it while the radio receives FM on the selected channel with MDC mute on (section 5), not transmitting, not a hotspot, not
scanning, and not on the APRS receive frequency. APRS keeps the path there. It lets go of the path before a tune out
of FM or onto the APRS frequency, as APRS does. Monitor plays a burst. Dual watch's second receiver doesn't take the
speaker during a mute.

The radio task reads the audio once a poll (25 ms), and the board hands it over in its own blocks. The chirp is the
trigger's 15 to 25 ms plus up to one poll plus the board's block latency. A detector woken by each block would remove
the poll's share.

`mdc_dos_rx_enable(false)` turns it off at run time (the tests). A channel without MDC mute never takes the path.

## 5. Settings

**Per channel.** `channel_t.mdc_dos`, off by default. Stored in the channel record's flag 3 (offset 0x32) bits 1-0:
2 = on, any other value off, so a record filled with 0xFF or 0x00 reads as off ([open-firmware-cps.md](open-firmware-cps.md)
7.3.3). The firmware and the web Codeplug Editor write the bits only when the setting changes, so the vendor's bits 7-2
stay as read. Edited in the channel menu ("MDC mute", FM channels, not on a listen-only band), the web Codeplug Editor
(the "MDC1200 Mute" box), and CSV (the "MDC Mute" column). qdmr has no such field: an export notes the channels that
lose it.

**For the radio** (Settings > Talk, `radio_settings_t.mdc_*`, stored in `settings_t.rs_mdc`,
[settings-store.md](settings-store.md) 3):

| Row | Values | Default | Meaning |
| --- | --- | --- | --- |
| MDC mute trigger | Normal, Fast, Strict | Normal | The detector's preset (`mdc_dos_params_preset`). Normal mutes after a 15 ms run. Fast after 10 ms: a shorter chirp, more risk of a false mute on voice or noise. Strict after 20 ms, with 65 % of the zero crossing intervals in class instead of 60 %: fewer false mutes, a longer chirp |
| MDC mute hang | 0 to 200 ms, steps of 10 | 40 ms | The mute holds this long after the burst's energy drops. Longer covers a fade in the burst; shorter gives back the speaker sooner after a post-ID |
| MDC mute limit | 200 to 2000 ms, steps of 100 | 600 ms | The longest mute. A stuck carrier of MSK or a long false trigger unmutes here. Raise it if long MDC bursts (several packets) unmute before their end |

The host tests run every case of section 3.1 with each preset; all three mute every test burst and none of the voice
or tone cases. They don't show Strict's lower false-mute rate, because Normal has no false mute on that set either:
that needs off-air audio.

## 6. Not yet

- A sync word confirm. It needs an MDC1200 demodulator and lets a false trigger end within about 100 ms.
- Decoding the caller's unit ID, encoding MDC1200 on transmit.
- A wake per audio block, for a shorter chirp.
- Debug link view keys and live tuning of the parameters.
