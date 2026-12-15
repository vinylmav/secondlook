# SecondLook — Dataset & `.slr` Format (`docs/DATA.md`)

## 1. Source Dataset & Citation

- **Dataset:** PhysioNet / Computing in Cardiology Challenge 2015 Training Set (`challenge-2015/1.0.0`)
- **URL:** https://physionet.org/content/challenge-2015/1.0.0/
- **License:** Open Data Commons Attribution License v1.0 (ODC-By 1.0)
- **Raw files:** `data/raw/RECORDS`, `data/raw/ALARMS`, `data/raw/SHA256SUMS`, plus 750 pairs of `<record>.hea` + `<record>.mat` (never committed; fetched via `tools/fetch_data.sh`).

### Exact Citation (from dataset page)

> When using this resource, please cite the original publication: Clifford GD, Silva I, Moody B, Li Q, Kella D, Shahin A, Kooistra T, Perry D, Mark RG. The PhysioNet/computing in cardiology challenge 2015: reducing false arrhythmia alarms in the ICU. In 2015 Computing in Cardiology Conference (CinC) 2015 Sep 6 (pp. 273-276). IEEE. https://www.cinc.org/archives/2015/pdf/0273.pdf

Please also include the standard PhysioNet platform citation when referencing PhysioNet hosting:
> Pollard, T., Moody, B. E., Lehman, L., Gow, B., Fernandes, C., Xie, C., Johnson, A., Mark, R. G., & Heldt, T. (2026). PhysioNet as a global platform for biomedical research. Nature Health. https://doi.org/10.1038/s44360-026-00096-z

---

## 2. Dataset Inspection Summary (All 750 Records)

Inspected from `data/raw/RECORDS`, `data/raw/ALARMS`, and all 750 `.hea`/`.mat` files:
- **Record count:** `750` (`RECORDS` order matches `ALARMS` 1:1)
- **Sampling rate (`fs`):** `250` Hz across all 750 records
- **Alarm onset (`alarm_sample`):** `5:00` = `75,000` samples across all 750 records
- **Record lengths:**
  - Real-time (`...s`): `375` records, `75,000` samples (`5:00`, ends at alarm onset)
  - Retrospective (`...l`): `375` records, `82,500` samples (`5:30`, includes 30 s post-alarm data)
- **Label encoding in `ALARMS`:** `1` = true alarm, `0` = false alarm
- **Zero `adc_gain` channels:** `0`
- **Missing (`NaN`) samples:** `3,310,217` across all records/channels (`0` valid ADC samples needed clamping away from `INT16_MIN`)

### Channel Names Observed & `.slr` Kind Mapping

| WFDB Signal Name | `.slr` `kind` | Meaning | Occurrences across 750 records |
|---|---|---|---|
| `II` | `1` (`ECG`) | ECG lead II | 728 |
| `V` | `1` (`ECG`) | ECG precordial lead V | 684 |
| `III` | `1` (`ECG`) | ECG lead III | 39 |
| `MCL` | `1` (`ECG`) | Modified chest lead | 28 |
| `I` | `1` (`ECG`) | ECG lead I | 13 |
| `aVF` | `1` (`ECG`) | Augmented limb lead aVF | 3 |
| `aVR` | `1` (`ECG`) | Augmented limb lead aVR | 3 |
| `aVL` | `1` (`ECG`) | Augmented limb lead aVL | 2 |
| `PLETH` | `2` (`PPG`) | Pulse oximeter plethysmogram | 627 |
| `ABP` | `3` (`ABP`) | Arterial blood pressure | 343 |
| `RESP` | `0` (`OTHER`) | Respiration impedance | 278 |

### Per-Type Table (`tools/convert.py --check`)

```text
Verified 750 .slr files (total INT16_MIN missing samples = 3310217):

Alarm Type                | Code |  True | False | Total |  ...s |  ...l
--------------------------------------------------------------------------
Asystole                  | ASY  |    22 |   100 |   122 |    59 |    63
Bradycardia               | EBR  |    46 |    43 |    89 |    45 |    44
Tachycardia               | ETC  |   131 |     9 |   140 |    72 |    68
Ventricular_Tachycardia   | VTA  |    89 |   252 |   341 |   169 |   172
Ventricular_Flutter_Fib   | VFB  |     6 |    52 |    58 |    30 |    28
--------------------------------------------------------------------------
Total                     | ALL  |   294 |   456 |   750 |   375 |   375
```

---

## 3. `.slr` Binary Format Specification (Little-Endian)

All integers and IEEE-754 floats are little-endian. One `data/slr/<record>.slr` file per record:

- **File Header (24 bytes):**
  - `magic` (`char[4]`): `"SLR1"`
  - `version` (`uint16_t`): `1`
  - `nchan` (`uint16_t`): `1..8`
  - `fs` (`uint32_t`): `250`
  - `nsamples` (`uint32_t`): `75000` (`...s`) or `82500` (`...l`)
  - `alarm_sample` (`uint32_t`): `75000`
  - `alarm_type` (`uint8_t`): `1=ASY`, `2=EBR`, `3=ETC`, `4=VTA`, `5=VFB`
  - `label` (`uint8_t`): `1=true alarm`, `0=false alarm`
  - `reserved` (`uint8_t[2]`): `{0, 0}`
- **Channel Table (`nchan` × 20 bytes):**
  - `name` (`char[8]`): NUL-padded ASCII channel name
  - `kind` (`uint8_t`): `1=ECG`, `2=PPG`, `3=ABP`, `0=OTHER`
  - `pad` (`uint8_t[3]`): `{0, 0, 0}`
  - `gain` (`float`): ADC units per physical unit (`> 0`)
  - `base` (`float`): ADC baseline
- **Sample Matrix (`2 × nsamples × nchan` bytes):**
  - `int16_t samples[nsamples][nchan]` interleaved row-major.
  - `INT16_MIN` (`-32768`) denotes a missing sample (`NaN` in physical units).
  - Physical conversion in C: `val = (raw == INT16_MIN) ? NAN : ((float)raw - base) / gain`.
