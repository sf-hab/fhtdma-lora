#pragma once
struct CODEC2;
#define CODEC2_MODE_3200 0
#define CODEC2_MODE_2400 1
#define CODEC2_MODE_1600 2
#define CODEC2_MODE_1200 4
struct CODEC2* codec2_create(int mode); void codec2_destroy(struct CODEC2*);
void codec2_encode(struct CODEC2*, unsigned char* bits, short speech_in[]);
void codec2_decode(struct CODEC2*, short speech_out[], const unsigned char* bits);
int codec2_samples_per_frame(struct CODEC2*); int codec2_bits_per_frame(struct CODEC2*);
void codec2_set_lpc_post_filter(struct CODEC2*, int enable, int bass_boost, float beta, float gamma);
