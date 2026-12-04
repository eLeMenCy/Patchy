/**
 * ValueToArtNetPax — Value → Art-Net (v0.1.3, the Value hub's Art-Net side)
 *
 * The Value to DMX Pax, built for Art-Net: same source (user, 2026-12-04),
 * so a fix to one fixes both. See ValueToDMXPax.cpp for everything;
 * PAX_ARTNET switches the name, the output type (the host sends the frame
 * written to ctx->dmxFrameOut as Art-Net) and adds 8 Universe.
 */
#define PAX_ARTNET 1
#include "../ValueToDMXPax/ValueToDMXPax.cpp"
