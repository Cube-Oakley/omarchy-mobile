# Offline GSL replay

Qualcomm's open graph service (GSL, from audioreach-graphservices) run on the
host against stock's ACDB, with `gpr_fake.c` in place of the GPR transport:
every packet GSL would send to the DSP is logged (out-of-band payloads
resolved through its shared-memory maps) and answered as a healthy SPF
would. `replay.c` follows PAL's voice call start: open RX and TX, VCPM's
VSID, TX channel information and calibration keys, then prepare and start.

    ./build.sh                     # G=<audioreach-graphservices clone>
    ./replay ACDB LOG [AD] [AC] [A2] [A3]   # TX/RX device-PP, RX/TX device key values
                                   # speaker: AD000009 AC000005 A2000001 A3000001
    python3 decode.py LOG          # commands and their parameter records
    python3 gsl-bundle.py LOG OUT [CHANNELS]   # ARVOICE1 bundles, stock shape

The logs and bundles carry stock calibration: keep them under `out/`.
