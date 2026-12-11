# SecondLook

Bedside arrhythmia alarm cross-verification on **QNX 8.0** (QNX Global Hackathon — Robotics & Medical).

> **Research demo, not a medical device.** This software is a hackathon prototype evaluated on public retrospective/real-time ICU recordings and is not intended for clinical use.

## Safety Invariant

*An alarm only gets quieter if a healthy verifier delivers a `SUSPECT` verdict before the 250 ms hold deadline. Every failure makes it louder.*

## Status

Repository initialized (P0/P1 in progress). See [docs/PLAN.md](docs/PLAN.md) and [docs/STATUS.md](docs/STATUS.md).

## License

Apache-2.0 — see [LICENSE](LICENSE).
