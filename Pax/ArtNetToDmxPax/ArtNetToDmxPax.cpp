/**
 * ArtNetToDmxPax — Art-Net → DMX bridge (v0.1.4)
 *
 * The DMX → Art-Net bridge's source, built the other way round (user: one
 * source again). See DmxToArtNetPax.cpp; PAX_TO_DMX switches the name, the
 * port types and drops Universe (no filter: the Art-Net In decides).
 */
#define PAX_TO_DMX 1
#include "../DmxToArtNetPax/DmxToArtNetPax.cpp"
