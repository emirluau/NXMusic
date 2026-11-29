// Spectrum analyser for the app's visualizer: a 1024-point FFT over the audio
// about to be played, folded into log-spaced bands.
#pragma once
#include "ytm/ipc.h"

// `stereo` is interleaved float L/R at 48 kHz, `frames` stereo frames.
void computeSpectrum(const float *stereo, int frames, YtmSpectrum &out);
