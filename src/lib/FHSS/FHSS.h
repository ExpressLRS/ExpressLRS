#pragma once

#include "targets.h"
#include "random.h"

#if defined(RADIO_MULTI)
// The register unit (FREQ_STEP) is the fitted chip's, see MultiRadioDriver.h. The LR
// drivers' FREQ_STEP is the SX127x's.
#define FreqCorrectionMax (radioChip == RADIO_CHIP_SX128X ? (int32_t)(200000/SX1280_FREQ_STEP) : (int32_t)(100000/SX127X_FREQ_STEP))
#elif defined(RADIO_SX127X)
#define FreqCorrectionMax ((int32_t)(100000/FREQ_STEP))
#elif defined(RADIO_SX128X)
#define FreqCorrectionMax ((int32_t)(200000/FREQ_STEP))
#elif defined(RADIO_LR1121)
#define FreqCorrectionMax ((int32_t)(100000/FREQ_STEP)) // TODO - This needs checking !!!
#elif defined(RADIO_LR2021)
#define FreqCorrectionMax ((int32_t)(100000/FREQ_STEP)) // TODO - This needs checking !!!
#endif
#define FreqCorrectionMin (-FreqCorrectionMax)

#if defined(RADIO_MULTI) && (defined(RADIO_LR1121) || defined(RADIO_LR2021))
// Register units with 8 extra bits of spread on an SX12xx, Hz on an LR chip: set with
// FHSSconfig in FHSSrandomiseFHSSsequence(). The tables are converted in FHSS.cpp.
extern uint8_t freqSpreadShift;
#define FREQ_SPREAD_SCALE (1u << freqSpreadShift)
#elif defined(RADIO_LR1121) || defined(RADIO_LR2021) || defined(UNIT_TEST)
#define FREQ_HZ_TO_REG_VAL(freq) (freq)
#define FREQ_SPREAD_SCALE 1
#else
#define FREQ_HZ_TO_REG_VAL(freq) ((uint32_t)((double)freq/(double)FREQ_STEP))
#define FREQ_SPREAD_SCALE 256
#endif

#define FHSS_SEQUENCE_LEN 256
#define FHSS_MAX_EXCLUDED_RANGES 4

typedef struct {
    uint8_t start;  // First excluded channel index
    uint8_t end;    // Last excluded channel index (inclusive)
} fhss_excluded_range_t;

typedef struct {
    const char  *domain;
    uint32_t    freq_start;
    uint32_t    freq_stop;
    uint32_t    freq_count;
    uint32_t    freq_center;
    uint8_t     excluded_count;  // Number of excluded channel ranges
    // Excluded ranges must be in ascending order and must not overlap
    fhss_excluded_range_t excluded_ranges[FHSS_MAX_EXCLUDED_RANGES];
} fhss_config_t;

extern volatile uint8_t FHSSptr;
extern int32_t FreqCorrection;      // Only used for the SX1276
extern int32_t FreqCorrection_2;    // Only used for the SX1276

// Primary Band
extern uint16_t primaryBandCount;
extern uint8_t FHSSusableChannels;
extern uint32_t freq_spread;
extern uint8_t FHSSsequence[];
extern uint8_t sync_channel;
extern const fhss_config_t *FHSSconfig;

// DualBand Variables
#if defined(RADIO_LR1121) || defined(RADIO_LR2021) || defined(UNIT_TEST)
extern bool FHSSusePrimaryFreqBand;
extern bool FHSSuseDualBand;
extern uint16_t secondaryBandCount;
extern uint8_t FHSSusableChannelsDual;
extern uint32_t freq_spread_DualBand;
extern uint8_t FHSSsequence_DualBand[];
extern uint8_t sync_channel_DualBand;
extern const fhss_config_t *FHSSconfigDualBand;
#else
// Single band radios never leave the primary band. The constants let the
// compiler drop the dual band branches below, and the aliases keep those
// branches compiling without a second sequence table in RAM.
constexpr bool FHSSusePrimaryFreqBand = true;
constexpr bool FHSSuseDualBand = false;
constexpr uint16_t secondaryBandCount = 0;
constexpr uint8_t FHSSusableChannelsDual = 0;
[[maybe_unused]] static uint32_t &freq_spread_DualBand = freq_spread;
[[maybe_unused]] static uint8_t *const FHSSsequence_DualBand = FHSSsequence;
[[maybe_unused]] static uint8_t &sync_channel_DualBand = sync_channel;
[[maybe_unused]] static const fhss_config_t *&FHSSconfigDualBand = FHSSconfig;
#endif

// version/domain string
extern char version_domain[];

// create and randomise an FHSS sequence
void FHSSrandomiseFHSSsequence(uint32_t seed);
// Build one band's sequence, starting each block with the band's sync channel,
// and return the number of entries written, always a whole multiple of the
// band's usable (non-excluded) channel count.
uint16_t FHSSrandomiseFHSSsequenceBuild(uint32_t seed, const fhss_config_t *config, uint8_t *sequence);
// Return the valid channel approximately half a band away from channel.
uint8_t FHSSgetGeminiChannel(const fhss_config_t *config, uint8_t channel);

// add domain info for Lua
void addDomainInfo(char *version_domain, uint8_t maxlen);

static inline uint32_t FHSSgetMinimumFreq(void)
{
    return FHSSconfig->freq_start;
}

static inline uint32_t FHSSgetMaximumFreq(void)
{
    return FHSSconfig->freq_stop;
}

// The number of frequencies for this regulatory domain
static inline uint32_t FHSSgetChannelCount(void)
{
    return FHSSusePrimaryFreqBand ? FHSSusableChannels : FHSSusableChannelsDual;
}

// how far the shared hop index may advance in the current mode. This is not any
// one band's table length, so never size a sequence build from it
static inline uint16_t FHSSgetSequenceCount()
{
    if (FHSSuseDualBand) // Use the smaller of the 2 bands as not to go beyond the max index for each sequence.
    {
        if (primaryBandCount < secondaryBandCount)
        {
            return primaryBandCount;
        }
        else
        {
            return secondaryBandCount;
        }
    }

    if (FHSSusePrimaryFreqBand)
    {
        return primaryBandCount;
    }
    else
    {
        return secondaryBandCount;
    }
}

// get the initial frequency, which is also the sync channel
static inline uint32_t FHSSgetInitialFreq()
{
    if (FHSSusePrimaryFreqBand)
    {
        return FHSSconfig->freq_start + (sync_channel * freq_spread / FREQ_SPREAD_SCALE) - FreqCorrection;
    }
    else
    {
        return FHSSconfigDualBand->freq_start + (sync_channel_DualBand * freq_spread_DualBand / FREQ_SPREAD_SCALE);
    }
}

// Get the current sequence pointer
static inline uint8_t FHSSgetCurrIndex()
{
    return FHSSptr;
}

// Is the current frequency the sync frequency
static inline uint8_t FHSSonSyncChannel()
{
    if (FHSSusePrimaryFreqBand)
    {
        return FHSSsequence[FHSSptr] == sync_channel;
    }
    else
    {
        return FHSSsequence_DualBand[FHSSptr] == sync_channel_DualBand;
    }
}

// Set the sequence pointer, used by RX on SYNC
static inline void FHSSsetCurrIndex(const uint8_t value)
{
    FHSSptr = value % FHSSgetSequenceCount();
}

// Advance the pointer to the next hop and return the frequency of that channel
static inline uint32_t FHSSgetNextFreq()
{
    FHSSptr = (FHSSptr + 1) % FHSSgetSequenceCount();

    if (FHSSusePrimaryFreqBand)
    {
        return FHSSconfig->freq_start + (freq_spread * FHSSsequence[FHSSptr] / FREQ_SPREAD_SCALE) - FreqCorrection;
    }
    else
    {
        return FHSSconfigDualBand->freq_start + (freq_spread_DualBand * FHSSsequence_DualBand[FHSSptr] / FREQ_SPREAD_SCALE);
    }
}

static inline const char *FHSSgetRegulatoryDomain()
{
    if (FHSSusePrimaryFreqBand)
    {
        return FHSSconfig->domain;
    }
    else
    {
        return FHSSconfigDualBand->domain;
    }
}

// Get frequency offset by half of the domain frequency range
static inline uint32_t FHSSGeminiFreq(uint8_t FHSSsequenceIdx)
{
    uint32_t freq;

    if (FHSSusePrimaryFreqBand)
    {
        const uint8_t pairedChannel = FHSSgetGeminiChannel(FHSSconfig, FHSSsequenceIdx);
        freq = FHSSconfig->freq_start + (freq_spread * pairedChannel / FREQ_SPREAD_SCALE) - FreqCorrection_2;
    }
    else
    {
        const uint8_t pairedChannel = FHSSgetGeminiChannel(FHSSconfigDualBand, FHSSsequenceIdx);
        freq = FHSSconfigDualBand->freq_start + (freq_spread_DualBand * pairedChannel / FREQ_SPREAD_SCALE);
    }

    return freq;
}

static inline uint32_t FHSSgetGeminiFreq()
{
    if (FHSSuseDualBand)
    {
        // When using Dual Band there is no need to calculate an offset frequency. Unlike Gemini with 2 frequencies in the same band.
        return FHSSconfigDualBand->freq_start + (FHSSsequence_DualBand[FHSSptr] * freq_spread_DualBand / FREQ_SPREAD_SCALE);
    }
    else
    {
        if (FHSSusePrimaryFreqBand)
        {
            return FHSSGeminiFreq(FHSSsequence[FHSSgetCurrIndex()]);
        }
        else
        {
            return FHSSGeminiFreq(FHSSsequence_DualBand[FHSSgetCurrIndex()]);
        }
    }
}

static inline uint32_t FHSSgetInitialGeminiFreq()
{
    if (FHSSuseDualBand)
    {
        return FHSSconfigDualBand->freq_start + (sync_channel_DualBand * freq_spread_DualBand / FREQ_SPREAD_SCALE);
    }
    else
    {
        if (FHSSusePrimaryFreqBand)
        {
            return FHSSGeminiFreq(sync_channel);
        }
        else
        {
            return FHSSGeminiFreq(sync_channel_DualBand);
        }
    }
}
