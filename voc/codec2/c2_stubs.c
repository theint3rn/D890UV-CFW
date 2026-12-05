/*
 * c2_stubs.c - symbols that upstream codec2.c / quantise.c reference for the Codec 2 modes this build leaves out
 * (2400, 1400, 1300, 1200, 700C, 450: compiled with CODEC2_MODE_EN_DEFAULT=0, only 3200 and 1600 enabled).
 * codec2_create() refuses the disabled modes, so none of this is ever used: the codebooks are empty and the
 * functions are never called. They exist only so the objects link without dragging in newamp1.c and the large
 * codebooks.
 */
#include "defines.h"
#include "newamp1.h"

const struct lsp_codebook lsp_cbjmv[] = {{0, 0, 0, 0}};
const struct lsp_codebook ge_cb[] = {{0, 0, 0, 0}};
const struct lsp_codebook newamp1vq_cb[] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
const struct lsp_codebook newamp1_energy_cb[] = {{0, 0, 0, 0}};

void resample_rate_L(C2CONST *c2const, MODEL *model, float rate_K_vec[], float rate_K_sample_freqs_kHz[], int K)
{
    (void)c2const; (void)model; (void)rate_K_vec; (void)rate_K_sample_freqs_kHz; (void)K;
}

void newamp1_model_to_indexes(C2CONST *c2const, int indexes[], MODEL *model, float rate_K_vec[],
                              float rate_K_sample_freqs_kHz[], int K, float *mean, float rate_K_vec_no_mean[],
                              float rate_K_vec_no_mean_[], float *se, float *eq, int eq_en)
{
    (void)c2const; (void)indexes; (void)model; (void)rate_K_vec; (void)rate_K_sample_freqs_kHz; (void)K;
    (void)mean; (void)rate_K_vec_no_mean; (void)rate_K_vec_no_mean_; (void)se; (void)eq; (void)eq_en;
}

void newamp1_indexes_to_model(C2CONST *c2const, MODEL model_[], COMP H[], float interpolated_surface_[],
                              float prev_rate_K_vec_[], float *Wo_left, int *voicing_left,
                              float rate_K_sample_freqs_kHz[], int K, codec2_fft_cfg fwd_cfg,
                              codec2_fft_cfg inv_cfg, int indexes[], float user_rate_K_vec_no_mean_[],
                              int post_filter_en)
{
    (void)c2const; (void)model_; (void)H; (void)interpolated_surface_; (void)prev_rate_K_vec_; (void)Wo_left;
    (void)voicing_left; (void)rate_K_sample_freqs_kHz; (void)K; (void)fwd_cfg; (void)inv_cfg; (void)indexes;
    (void)user_rate_K_vec_no_mean_; (void)post_filter_en;
}
