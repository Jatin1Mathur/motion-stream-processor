# Data

## basicmotions/ (bundled)

**BasicMotions** from the UEA & UCR Time Series Classification Archive
(Bagnall, Dau, Lines, Flynn, Large, Bostrom, Southam, Keogh: *The UEA multivariate
time series classification archive, 2018*, arXiv:1811.00075). Copied from the
`aeon` Python package (`aeon/datasets/data/BasicMotions`).

- 4 students wearing a smartwatch, 4 activities: Standing, Walking, Running, Badminton
- 80 recordings (TRAIN 40 + TEST 40) of 10 s at 10 Hz = 100 samples each
- 6 channels: accelerometer x/y/z (user acceleration, gravity removed, m/s^2) and
  gyroscope x/y/z (rad/s)
- Format: `.ts` (sktime/aeon), parsed by `python/msp_tools/datasets.py`

The project uses all 80 recordings and evaluates with its own grouped
cross-validation, not the archive's fixed train/test split.

## ucihar/ (download)

**Human Activity Recognition Using Smartphones** (Anguita, Ghio, Oneto, Parra,
Reyes-Ortiz, ESANN 2013), UCI Machine Learning Repository, CC BY 4.0.
Download with `scripts/download_ucihar.sh` (about 60 MB, not committed).
