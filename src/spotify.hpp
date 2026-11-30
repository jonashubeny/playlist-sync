#pragma once

#include <string>
#include <vector>

#include "http.hpp"
#include "pisnicka.hpp"

namespace ps {

// Nacte skladby z playlistu/alb na Spotify. Skladba, ktera je ve vic
// playlistech, je ve vysledku jednou, na miste prvniho vyskytu.
// Data se ctou z embed stranky (open.spotify.com/embed/<typ>/<id>, blok
// __NEXT_DATA__); kdyz Spotify stranku zmeni, rozbije se to tady.
// Spotify vraci nejvys 100 skladeb na playlist.
std::vector<Pisnicka> nactiZeSpotify(Http& http, const std::vector<std::string>& adresy);

}  // namespace ps
