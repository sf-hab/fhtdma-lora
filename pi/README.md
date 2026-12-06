# Raspberry Pi bridge: moved

The Pi bridge software (high node steps 2 and 3: `fhbridge.py`, its test, installer,
service and setup guide) now lives in its own repository:

**https://github.com/dcmk1mr2/fhtdma-pi**

The node side (step 1, `set bridge on`) stays here in the firmware: `src/bridge.h` and
`src/bridgeframe.h`. Firmware 0.25.0 or later works with fhtdma-pi 1.1.

What users can type once nets are bridged: `@CALL text` reaches a call on another net,
`@ALL text` goes to every net, `#NETB text` (or `#NETB,NETC text`) goes to the named nets.

## Contact

- Martin, W6MRR: W6MRR@ARRL.net
- SF-HAB: https://SF-HAB.org
