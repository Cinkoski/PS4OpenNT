# HDMI audio status

Audio spans the DCE8/ICC bridge logic in `drivers/gpu/ps4gpu`, the boot display bridge in `boot/uefi`, repo-owned `hdaudbus`/`hdaudio` replacements, and residual shared Core Audio contracts.

HDMI routing and visible audio endpoint activation have console evidence. Audible playback has also occurred, but gaps under a continuous tone remain unresolved. A successful endpoint query, stream completion or HDMI unmute alone is not acceptance.

