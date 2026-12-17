#include "audio_codec.h"

#include <string.h>

/* ITU-T G.711 mu-law decoding lookup table (code 0x00..0xFF -> linear s16). */
static const int16_t k_mulaw_decode_table[256] = {
	-32124, -31100, -30076, -29052, -28028, -27004, -25980, -24956,
	-23932, -22908, -21884, -20860, -19836, -18812, -17788, -16764,
	-15996, -15484, -14972, -14460, -13948, -13436, -12924, -12412,
	-11900, -11388, -10876, -10364,  -9852,  -9340,  -8828,  -8316,
	 -7932,  -7676,  -7420,  -7164,  -6908,  -6652,  -6396,  -6140,
	 -5884,  -5628,  -5372,  -5116,  -4860,  -4604,  -4348,  -4092,
	 -3900,  -3772,  -3644,  -3516,  -3388,  -3260,  -3132,  -3004,
	 -2876,  -2748,  -2620,  -2492,  -2364,  -2236,  -2108,  -1980,
	 -1884,  -1820,  -1756,  -1692,  -1628,  -1564,  -1500,  -1436,
	 -1372,  -1308,  -1244,  -1180,  -1116,  -1052,   -988,   -924,
	  -876,   -844,   -812,   -780,   -748,   -716,   -684,   -652,
	  -620,   -588,   -556,   -524,   -492,   -460,   -428,   -396,
	  -372,   -356,   -340,   -324,   -308,   -292,   -276,   -260,
	  -244,   -228,   -212,   -196,   -180,   -164,   -148,   -132,
	  -120,   -112,   -104,    -96,    -88,    -80,    -72,    -64,
	   -56,    -48,    -40,    -32,    -24,    -16,     -8,      0,
	 32124,  31100,  30076,  29052,  28028,  27004,  25980,  24956,
	 23932,  22908,  21884,  20860,  19836,  18812,  17788,  16764,
	 15996,  15484,  14972,  14460,  13948,  13436,  12924,  12412,
	 11900,  11388,  10876,  10364,   9852,   9340,   8828,   8316,
	  7932,   7676,   7420,   7164,   6908,   6652,   6396,   6140,
	  5884,   5628,   5372,   5116,   4860,   4604,   4348,   4092,
	  3900,   3772,   3644,   3516,   3388,   3260,   3132,   3004,
	  2876,   2748,   2620,   2492,   2364,   2236,   2108,   1980,
	  1884,   1820,   1756,   1692,   1628,   1564,   1500,   1436,
	  1372,   1308,   1244,   1180,   1116,   1052,    988,    924,
	   876,    844,    812,    780,    748,    716,    684,    652,
	   620,    588,    556,    524,    492,    460,    428,    396,
	   372,    356,    340,    324,    308,    292,    276,    260,
	   244,    228,    212,    196,    180,    164,    148,    132,
	   120,    112,    104,     96,     88,     80,     72,     64,
	    56,     48,     40,     32,     24,     16,      8,      0
};

/* ITU-T G.711 A-law decoding lookup table (code 0x00..0xFF -> linear s16). */
static const int16_t k_alaw_decode_table[256] = {
	 -5504,  -5248,  -6016,  -5760,  -4480,  -4224,  -4992,  -4736,
	 -7552,  -7296,  -8064,  -7808,  -6528,  -6272,  -7040,  -6784,
	 -2752,  -2624,  -3008,  -2880,  -2240,  -2112,  -2496,  -2368,
	 -3776,  -3648,  -4032,  -3904,  -3264,  -3136,  -3520,  -3392,
	-22016, -20992, -24064, -23040, -17920, -16896, -19968, -18944,
	-30208, -29184, -32256, -31232, -26112, -25088, -28160, -27136,
	-11008, -10496, -12032, -11520,  -8960,  -8448,  -9984,  -9472,
	-15104, -14592, -16128, -15616, -13056, -12544, -14080, -13568,
	  -344,   -328,   -376,   -360,   -280,   -264,   -312,   -296,
	  -472,   -456,   -504,   -488,   -408,   -392,   -440,   -424,
	   -88,    -72,   -120,   -104,    -24,     -8,    -56,    -40,
	  -216,   -200,   -248,   -232,   -152,   -136,   -184,   -168,
	 -1376,  -1312,  -1504,  -1440,  -1120,  -1056,  -1248,  -1184,
	 -1888,  -1824,  -2016,  -1952,  -1632,  -1568,  -1760,  -1696,
	  -688,   -656,   -752,   -720,   -560,   -528,   -624,   -592,
	  -944,   -912,  -1008,   -976,   -816,   -784,   -880,   -848,
	  5504,   5248,   6016,   5760,   4480,   4224,   4992,   4736,
	  7552,   7296,   8064,   7808,   6528,   6272,   7040,   6784,
	  2752,   2624,   3008,   2880,   2240,   2112,   2496,   2368,
	  3776,   3648,   4032,   3904,   3264,   3136,   3520,   3392,
	 22016,  20992,  24064,  23040,  17920,  16896,  19968,  18944,
	 30208,  29184,  32256,  31232,  26112,  25088,  28160,  27136,
	 11008,  10496,  12032,  11520,   8960,   8448,   9984,   9472,
	 15104,  14592,  16128,  15616,  13056,  12544,  14080,  13568,
	   344,    328,    376,    360,    280,    264,    312,    296,
	   472,    456,    504,    488,    408,    392,    440,    424,
	    88,     72,    120,    104,     24,      8,     56,     40,
	   216,    200,    248,    232,    152,    136,    184,    168,
	  1376,   1312,   1504,   1440,   1120,   1056,   1248,   1184,
	  1888,   1824,   2016,   1952,   1632,   1568,   1760,   1696,
	   688,    656,    752,    720,    560,    528,    624,    592,
	   944,    912,   1008,    976,    816,    784,    880,    848
};

const char *mws_audio_encoding_name(mws_audio_encoding_t encoding)
{
	switch (encoding) {
	case MWS_AUDIO_ENCODING_L16:
		return "l16";
	case MWS_AUDIO_ENCODING_MULAW:
		return "mulaw";
	case MWS_AUDIO_ENCODING_ALAW:
		return "alaw";
	default:
		return "unknown";
	}
}

const char *mws_audio_encoding_wire_format(mws_audio_encoding_t encoding)
{
	switch (encoding) {
	case MWS_AUDIO_ENCODING_L16:
		return "s16le";
	case MWS_AUDIO_ENCODING_MULAW:
		return "mulaw";
	case MWS_AUDIO_ENCODING_ALAW:
		return "alaw";
	default:
		return "unknown";
	}
}

uint32_t mws_audio_encoding_sample_bytes(mws_audio_encoding_t encoding)
{
	switch (encoding) {
	case MWS_AUDIO_ENCODING_MULAW:
	case MWS_AUDIO_ENCODING_ALAW:
		return 1U;
	case MWS_AUDIO_ENCODING_L16:
	default:
		return (uint32_t) sizeof(int16_t);
	}
}

uint8_t mws_audio_linear_to_mulaw(int16_t sample)
{
	uint32_t sign = 0U;
	uint32_t magnitude;
	uint32_t exponent = 7U;
	uint32_t mantissa;

	if (sample < 0) {
		sign = 0x80U;
		magnitude = (uint32_t) (-(int32_t) sample);
	} else {
		magnitude = (uint32_t) sample;
	}
	if (magnitude > 32635U) {
		magnitude = 32635U;
	}
	magnitude += 0x84U;

	while (exponent > 0U && !(magnitude & (1U << (exponent + 7U)))) {
		exponent--;
	}
	mantissa = (magnitude >> (exponent + 3U)) & 0x0FU;

	return (uint8_t) (~(sign | (exponent << 4U) | mantissa));
}

int16_t mws_audio_mulaw_to_linear(uint8_t code)
{
	return k_mulaw_decode_table[code];
}

uint8_t mws_audio_linear_to_alaw(int16_t sample)
{
	uint32_t sign = 0x80U;
	uint32_t magnitude;
	uint32_t exponent;
	uint32_t mantissa;
	uint8_t encoded;

	if (sample < 0) {
		sign = 0x00U;
		magnitude = (uint32_t) (-(int32_t) sample);
	} else {
		magnitude = (uint32_t) sample;
	}
	if (magnitude > 32767U) {
		magnitude = 32767U;
	}

	if (magnitude >= 256U) {
		exponent = 7U;
		while (exponent > 1U && !(magnitude & (1U << (exponent + 7U)))) {
			exponent--;
		}
		mantissa = (magnitude >> (exponent + 3U)) & 0x0FU;
		encoded = (uint8_t) (sign | (exponent << 4U) | mantissa);
	} else {
		mantissa = (magnitude >> 4U) & 0x0FU;
		encoded = (uint8_t) (sign | mantissa);
	}

	return (uint8_t) (encoded ^ 0x55U);
}

int16_t mws_audio_alaw_to_linear(uint8_t code)
{
	return k_alaw_decode_table[code];
}

void mws_audio_encode_pcm16(
		mws_audio_encoding_t encoding,
		const int16_t *pcm,
		size_t sample_count,
		uint8_t *out)
{
	size_t index;

	if (!pcm || !out || !sample_count) {
		return;
	}

	switch (encoding) {
	case MWS_AUDIO_ENCODING_MULAW:
		for (index = 0; index < sample_count; index++) {
			out[index] = mws_audio_linear_to_mulaw(pcm[index]);
		}
		break;
	case MWS_AUDIO_ENCODING_ALAW:
		for (index = 0; index < sample_count; index++) {
			out[index] = mws_audio_linear_to_alaw(pcm[index]);
		}
		break;
	case MWS_AUDIO_ENCODING_L16:
	default:
		for (index = 0; index < sample_count; index++) {
			uint16_t value = (uint16_t) pcm[index];

			out[index * 2U] = (uint8_t) (value & 0xFFU);
			out[index * 2U + 1U] = (uint8_t) ((value >> 8U) & 0xFFU);
		}
		break;
	}
}

void mws_audio_decode_to_pcm16(
		mws_audio_encoding_t encoding,
		const uint8_t *encoded,
		size_t sample_count,
		int16_t *pcm_out)
{
	size_t index;

	if (!encoded || !pcm_out || !sample_count) {
		return;
	}

	switch (encoding) {
	case MWS_AUDIO_ENCODING_MULAW:
		for (index = 0; index < sample_count; index++) {
			pcm_out[index] = k_mulaw_decode_table[encoded[index]];
		}
		break;
	case MWS_AUDIO_ENCODING_ALAW:
		for (index = 0; index < sample_count; index++) {
			pcm_out[index] = k_alaw_decode_table[encoded[index]];
		}
		break;
	case MWS_AUDIO_ENCODING_L16:
	default:
		for (index = 0; index < sample_count; index++) {
			uint16_t value = (uint16_t) encoded[index * 2U] |
					((uint16_t) encoded[index * 2U + 1U] << 8U);

			pcm_out[index] = (int16_t) value;
		}
		break;
	}
}
