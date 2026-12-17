#ifndef MWS_AUDIO_CODEC_H
#define MWS_AUDIO_CODEC_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
	MWS_AUDIO_ENCODING_L16 = 1,
	MWS_AUDIO_ENCODING_MULAW,
	MWS_AUDIO_ENCODING_ALAW
} mws_audio_encoding_t;

const char *mws_audio_encoding_name(mws_audio_encoding_t encoding);
const char *mws_audio_encoding_wire_format(mws_audio_encoding_t encoding);
uint32_t mws_audio_encoding_sample_bytes(mws_audio_encoding_t encoding);

uint8_t mws_audio_linear_to_mulaw(int16_t sample);
int16_t mws_audio_mulaw_to_linear(uint8_t code);

uint8_t mws_audio_linear_to_alaw(int16_t sample);
int16_t mws_audio_alaw_to_linear(uint8_t code);

void mws_audio_encode_pcm16(
		mws_audio_encoding_t encoding,
		const int16_t *pcm,
		size_t sample_count,
		uint8_t *out);

void mws_audio_decode_to_pcm16(
		mws_audio_encoding_t encoding,
		const uint8_t *encoded,
		size_t sample_count,
		int16_t *pcm_out);

#endif
