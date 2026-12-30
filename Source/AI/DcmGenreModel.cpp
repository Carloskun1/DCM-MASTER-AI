#include "DcmGenreModel.h"

namespace dcm
{

GenreScores classifyGenre (const AudioFeatures& f)
{
    GenreScores out {};

    if (! f.valid)
    {
        out.best = Genre::Unknown;
        out.confidence = 0.0f;
        for (int i = 0; i < numGenres; ++i) out.prob[i] = 1.0f / numGenres;
        return out;
    }

    /* feature normalisation helpers */
    const float sub   = f.subBassRatio;         // typical 0.02 (acoustic) .. 0.25 (trap)
    const float bass  = f.bassRatio;            // 0.05 .. 0.3
    const float mud   = f.mudRatio;             // 0.05 .. 0.25
    const float harsh = f.harshRatio;           // 0.02 .. 0.15
    const float sib   = f.sibilanceRatio;
    const float air   = f.airRatio;             // 0.005 .. 0.08
    const float crest = f.crestDb;              // 6 (loud/limited) .. 20 (dynamic)
    const float dens  = f.transientDensity;     // onsets/s: 1 .. 8
    const float cent  = f.spectralCentroid;     // Hz: 800 .. 4500
    const float corr  = f.correlation;          // 0.1 .. 1
    const float pres  = f.presenceRatio;
    const float vocal = f.vocalConfidence;

    auto g = [&] (float value, float lo, float hi)   // 0..1 membership
    {
        return juce::jlimit (0.0f, 1.0f, (value - lo) / juce::jmax (hi - lo, 1.0e-6f));
    };

    /* profile per genre: {sub, bass, dens, tilt(cent), crest, air, width, vocal} */
    struct Profile { float w[8]; };
    const Profile p[numGenres] =
    {
        /* Trap            */ { 1.0f, 0.9f, 0.75f, 0.30f, 0.25f, 0.25f, 0.5f, 0.45f },
        /* Trap Sad        */ { 0.9f, 0.8f, 0.55f, 0.25f, 0.35f, 0.30f, 0.6f, 0.65f },
        /* Trap Soul       */ { 0.8f, 0.8f, 0.55f, 0.30f, 0.40f, 0.35f, 0.65f, 0.75f },
        /* Trap Romantico  */ { 0.8f, 0.75f, 0.5f, 0.30f, 0.45f, 0.35f, 0.7f, 0.8f },
        /* RnB             */ { 0.6f, 0.7f, 0.45f, 0.35f, 0.5f, 0.4f, 0.7f, 0.85f },
        /* HipHop          */ { 0.75f, 0.75f, 0.65f, 0.32f, 0.35f, 0.25f, 0.5f, 0.55f },
        /* Pop             */ { 0.45f, 0.6f, 0.5f, 0.45f, 0.45f, 0.5f, 0.8f, 0.75f },
        /* Reggaeton       */ { 0.6f, 0.8f, 0.7f, 0.35f, 0.4f, 0.3f, 0.7f, 0.7f },
        /* Electronic      */ { 0.8f, 0.7f, 0.7f, 0.45f, 0.3f, 0.55f, 0.9f, 0.25f },
        /* Hyperpop        */ { 0.55f, 0.5f, 0.8f, 0.75f, 0.2f, 0.85f, 0.95f, 0.7f },
        /* Rock            */ { 0.2f, 0.55f, 0.55f, 0.5f, 0.65f, 0.35f, 0.8f, 0.6f },
        /* Acoustic        */ { 0.1f, 0.35f, 0.35f, 0.45f, 0.85f, 0.3f, 0.75f, 0.7f },
        /* Ballad          */ { 0.25f, 0.4f, 0.3f, 0.4f, 0.8f, 0.4f, 0.75f, 0.9f },
        /* Worship         */ { 0.3f, 0.45f, 0.3f, 0.42f, 0.7f, 0.45f, 0.8f, 0.85f },
        /* Unknown/general */ { 0.5f, 0.5f, 0.5f, 0.4f, 0.5f, 0.4f, 0.7f, 0.6f }
    };

    /* measured normalised values */
    const float m[8] =
    {
        g (sub, 0.02f, 0.22f),
        g (bass, 0.05f, 0.28f),
        g (dens, 1.0f, 6.0f),
        g (cent, 900.0f, 4000.0f),
        1.0f - g (crest, 6.0f, 18.0f),       // loudness-ness (limited)
        g (air, 0.005f, 0.06f),
        1.0f - g (corr, 0.15f, 0.95f),       // wideness
        vocal
    };

    for (int gi = 0; gi < numGenres; ++gi)
    {
        float score = 0.0f;
        for (int k = 0; k < 8; ++k)
            score += (1.0f - std::abs (m[k] - p[gi].w[k]));
        out.score[gi] = score / 8.0f;
    }

    /* softmax */
    float maxScore = -1.0e9f;
    for (int gi = 0; gi < numGenres; ++gi) maxScore = juce::jmax (maxScore, out.score[gi]);
    double sum = 0.0;
    for (int gi = 0; gi < numGenres; ++gi)
    {
        const double e = std::exp ((double) (out.score[gi] - maxScore) * 6.0);
        out.prob[gi] = (float) e;
        sum += e;
    }
    for (int gi = 0; gi < numGenres; ++gi) out.prob[gi] = (float) (out.prob[gi] / sum);

    int best = 0;
    for (int gi = 1; gi < numGenres; ++gi)
        if (out.prob[gi] > out.prob[best]) best = gi;
    out.best = (Genre) best;
    out.confidence = out.prob[best];
    return out;
}

} // namespace dcm
