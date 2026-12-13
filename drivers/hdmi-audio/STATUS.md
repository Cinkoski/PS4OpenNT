# HDMI audio status

Audio spans the DCE8/ICC bridge logic in `drivers/gpu/ps4gpu`, the boot display bridge in `boot/uefi`, and LiberNT `hdaudbus`/`hdaudio`/Core Audio patches.

HDMI routing and visible audio endpoint activation have console evidence. Audible playback has also occurred, but gaps under a continuous tone remain unresolved. A successful endpoint query, stream completion or HDMI unmute alone is not acceptance.

