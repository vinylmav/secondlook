# SecondLook

Bedside arrhythmia alarm cross-verification on **QNX 8.0** (QNX Global Hackathon — Robotics & Medical).

> **Research demo, not a medical device.** This software is a hackathon prototype evaluated on public retrospective/real-time ICU recordings and is not intended for clinical use.

## Safety Invariant

*An alarm only gets quieter if a healthy verifier delivers a `SUSPECT` verdict before the 250 ms hold deadline. Every failure makes it louder.*

## Status

Repository initialized (P0 host skeleton + P1 data pipeline complete). See [docs/PLAN.md](docs/PLAN.md), [docs/DATA.md](docs/DATA.md), and [docs/STATUS.md](docs/STATUS.md).

## Data Credit

Demo data uses the PhysioNet/CinC Challenge 2015 training set (750 ICU arrhythmia alarm recordings, Open Data Commons Attribution License v1.0):

> When using this resource, please cite the original publication: Clifford GD, Silva I, Moody B, Li Q, Kella D, Shahin A, Kooistra T, Perry D, Mark RG. The PhysioNet/computing in cardiology challenge 2015: reducing false arrhythmia alarms in the ICU. In 2015 Computing in Cardiology Conference (CinC) 2015 Sep 6 (pp. 273-276). IEEE. https://www.cinc.org/archives/2015/pdf/0273.pdf

## License

Apache-2.0 — see [LICENSE](LICENSE).
