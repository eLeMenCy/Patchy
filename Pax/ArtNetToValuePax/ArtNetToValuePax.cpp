/**
 * ArtNetToValuePax — Art-Net → Value (v0.1.3, the Value hub's Art-Net side)
 *
 * The DMX to Value Pax, built for Art-Net: same source (user, 2026-12-04 —
 * "definitively the way to go"), so a fix to one fixes both. See
 * DmxToValuePax.cpp for everything; PAX_ARTNET switches the name and the
 * input type (the host hands the Art-Net frame through ctx->dmxFrameIn).
 */
#define PAX_ARTNET 1
#include "../DmxToValuePax/DmxToValuePax.cpp"
