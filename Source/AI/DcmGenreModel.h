/*
    DcmGenreModel.h — musical style classification.

    Score-based classifier over measured features. Each genre template sums
    weighted deviations from its expected profile (sub-bass weight, bass
    weight, tempo/transient density, spectral tilt, crest, width, air).
    Scores convert to probabilities via softmax. Embedded and local — no
    network, no cloud.
*/
#pragma once

#include "../DcmDefinitions.h"
#include "DcmFeatures.h"

namespace dcm
{

struct GenreScores
{
    float score[numGenres] {};      // raw match score
    float prob[numGenres] {};       // softmax probabilities
    Genre best = Genre::Unknown;
    float confidence = 0.0f;
};

GenreScores classifyGenre (const AudioFeatures& f);

} // namespace dcm
