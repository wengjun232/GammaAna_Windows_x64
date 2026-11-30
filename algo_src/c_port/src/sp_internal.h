#ifndef SP_INTERNAL_H
#define SP_INTERNAL_H

/* 库内部共享声明。Qt5 程序只包含 include/specpipe.h。 */

#include "specpipe.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* 内置核素库静态表，由 tools/gen_tables.py 从 config/nuclides.json 生成。
   intensity 已换算成每衰变光子数。lines 为 [E_keV, I] 交替存放。 */
typedef struct sp_lib_entry {
    const char *name;
    int n_lines;
    const double *lines;
    const char *const *apps;
    int n_apps;
} sp_lib_entry_t;

typedef struct sp_exclude_entry {
    const char *name;
    int n_energies;
    const double *energies;
} sp_exclude_entry_t;

extern const sp_lib_entry_t sp_lib_entries[];
extern const int sp_lib_entries_count;
extern const double sp_shared_lines_keV[];
extern const int sp_shared_lines_count;
extern const sp_exclude_entry_t sp_exclude_entries[];
extern const int sp_exclude_entries_count;
extern const char *const sp_default_applications[];
extern const int sp_default_applications_count;

typedef struct sp_lib_line {
    double E_keV;
    double intensity;
    int column;
} sp_lib_line_t;

typedef struct sp_lib_view {
    int n_nuclides;
    char (*names)[SP_MAX_NAME];
    const sp_lib_entry_t **entries;
    int n_lines;
    sp_lib_line_t *lines;
} sp_lib_view_t;

struct sp_context {
    sp_config_t cfg;
    double *axis_keV;
    /* FWHM 三点分段模型预计算量 */
    double cf, alow2, s1, s2, f1sq, f2sq, f3sq;
    double e1, e2, e3;
    double width_factor_symmetric;
    sp_calibration_t *cal;
    int eff_loaded;
    double eff_poly[4];
    double eff_ref_keV;
};

/* ------------------------------ 通用工具 */

void *sp_malloc(size_t n);
void *sp_calloc(size_t n, size_t size);
void sp_free(void *p);
char *sp_strdup(const char *s);

sp_status_t sp_response_error(sp_response_t *r, sp_status_t code,
                              const char *message);
void sp_response_init(sp_response_t *r);

double sp_clip(double v, double lo, double hi);
double sp_polyval(const double *coef, int deg, double x);
sp_status_t sp_polyfit(const double *x, const double *y, int n, int deg,
                       double *coef);
sp_status_t sp_matrix_inverse(const double *a, int n, double *inv);
sp_status_t sp_linear_solve(double *a, double *b, int n, double *out);

double sp_fwhm2(const sp_context_t *ctx, double E_keV);
double sp_fwhm(const sp_context_t *ctx, double E_keV);
double sp_width_factor(double nu, double m, double asym_eps);
double sp_eff(const sp_context_t *ctx, double E_keV);

/* 输入谱按道中心线性插值到等间隔能量轴，out 长度 ctx->cfg.n_channels。
   输入道址为 0 起算的道号，输出道 i 的中心能量为 min+(i+0.5)*bin。 */
sp_status_t sp_spectrum_to_axis(const sp_context_t *ctx,
                                const sp_spectrum_t *spec, double *out);

/* scipy gaussian_filter1d(mode=reflect) 等价的一维高斯平滑。 */
void sp_gauss_smooth(const double *x, int n, double sigma, double *out);

/* 数值雅可比的 Levenberg-Marquardt，带上下界。cov_diag 可为 NULL。 */
typedef void (*sp_model_fn)(const double *q, int nq, const void *data,
                            double *resid, int nr);
sp_status_t sp_lm_fit(sp_model_fn fn, const void *data, double *q, int nq,
                      const double *lb, const double *ub, int nr,
                      int max_iter, double *chi2_red, double *cov_diag);

/* ------------------------------ 稀疏矩阵 */

sp_status_t sp_matrix_create(sp_matrix_t **out, int rows, int cols,
                             size_t nnz);
void sp_matrix_mul(const sp_matrix_t *m, const double *x, double *out);
void sp_matrix_tmul(const sp_matrix_t *m, const double *x, double *out);
sp_status_t sp_matrix_finalize_transpose(sp_matrix_t *m);

/* ------------------------------ 核素库视图 */

sp_status_t sp_lib_view_build(const sp_context_t *ctx,
                              const char *const *apps, int n_apps,
                              sp_lib_view_t *out);
void sp_lib_view_free(sp_lib_view_t *view);
int sp_lib_line_lower_bound(const sp_lib_line_t *lines, int n, double E);

/* ------------------------------ 刻度结果写入上下文 */

sp_status_t sp_context_adopt_calibration(sp_context_t *ctx,
                                         sp_calibration_t *cal);

/* ------------------------------ 反卷积供识别复用 */

typedef struct sp_deconv_result {
    double *phi;
    sp_peak_list_t *peaks;
    double deviance;
} sp_deconv_result_t;

sp_status_t sp_deconvolve_run(sp_context_t *ctx, const double *mu,
                              sp_deconv_result_t *out);
void sp_deconv_result_free(sp_deconv_result_t *r);

/* 峰表提取：在解卷积谱上寻峰并用响应矩阵列做局部加权拟合。 */
sp_status_t sp_extract_peaks(sp_context_t *ctx, const double *mu,
                             const double *phi, sp_peak_list_t *out);

#endif /* SP_INTERNAL_H */
