#ifndef _KROTOS_VOCODERFXPARAMS_H_
#define _KROTOS_VOCODERFXPARAMS_H_

#include "krotosTypes.h"

struct KrotosVocoderFXParams
{
    AkUInt32    iCarrier;
    AkReal32    fCarrierFrequency;
    AkReal32    fCarrierFrequencyMax;
    AkReal32    fCarrierFrequencyMin;
    AkUInt32    iCarrierWaveform;
    AkReal32    fEnvelopeAttackTime;
    AkReal32    fEnvelopeReleaseTime;
    AkUInt32    iPitchTrackerAlgorithm;
    AkReal32    fEQSlider[8 /*numberOfFftGains*/];
	AkReal32	wetVol;
	AkReal32	dryVol;

    void Reset()
    {
        // Init default parameters.
        iCarrier               = 1;         // Literal in Vocoder\PluginEditor.cpp => Vocoder::Carrier::OscillatorPitchTracking
        fCarrierFrequency      = 100.f;     //               "                     => 100
        fCarrierFrequencyMax   = 1000.f;    // vocoder::m_oscillatorFrequencyMaxInit
        fCarrierFrequencyMin   = 10.f;      // vocoder::m_oscillatorFrequencyMinInit
        iCarrierWaveform       = 2;         // vocoder::m_oscillatorShapeInit
        fEnvelopeAttackTime    = 1.0f;      // vocoder::m_envelopeDetectorAttackTimeInSecInit  * 1000.0f
        fEnvelopeReleaseTime   = 1.0f;      // vocoder::m_envelopeDetectorReleaseTimeInSecInit * 1000.0f
        iPitchTrackerAlgorithm = 3;         // vocoder::m_pitchTrackerAlgorithmInit
        for (int i = 0; i < 8 /*numberOfFftGains*/; ++i)
        {
            fEQSlider[i] = 1.0f;            // vocoder::m_eqGainInLinearInit
        }
		wetVol = 0;
		dryVol = -96.3f;
    }
} AK_ALIGN_DMA;

#endif // _KROTOS_VOCODERFXPARAMS_H_
