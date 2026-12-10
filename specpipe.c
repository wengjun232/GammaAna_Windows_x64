/* specpipe.c，由 tools/amalgamate.py 合并生成，版本 1.1.0。
   本文件与同目录的 specpipe.h 构成完整实现，加入工程直接编译即可，
   不依赖 CMake，也不链接 libspecpipe。它与静态库、共享库形式只能选
   一种使用，同时编入同一程序会造成重复定义。
   修改实现请改 src 下对应文件，再运行 tools/amalgamate.py 重建。
   代码使用 C11，只依赖标准库与数学库。
*/

#include "specpipe.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* ---------------- 内部共享声明，取自 src/sp_internal.h ---------------- */

/* 库内部共享声明。Qt5 程序只包含 include/specpipe.h。 */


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

/* ---------------- 内置核素线表，取自 src/sp_nuclides_data.h ----------- */

/* 由 tools/gen_tables.py 生成，不要手工修改。 */

static const double sp_lines_0[] = {497.08, 0.9131, 610.33, 0.0578};
static const char *const sp_apps_0[] = {"nuclear_electronics", "scene_mixed"};
static const double sp_lines_1[] = {511.8534, 0.205, 621.93, 0.0986, 1050.41, 0.01488};
static const char *const sp_apps_1[] = {"nuclear_electronics"};
static const double sp_lines_2[] = {88.0336, 0.03626};
static const char *const sp_apps_2[] = {"research", "nuclear_electronics", "calibration_extended"};
static const double sp_lines_3[] = {446.812, 0.0365, 620.3553, 0.0272, 657.76, 0.9438, 677.6217, 0.1056, 687.0091, 0.0645, 706.676, 0.1648, 744.2755, 0.0471, 763.9424, 0.2231, 818.0244, 0.0733, 884.6781, 0.74, 937.483, 0.3451, 1384.2931, 0.247, 1475.7792, 0.0403, 1505.028, 0.1316, 1562.294, 0.0121};
static const char *const sp_apps_3[] = {"nuclear_electronics", "research"};
static const double sp_lines_4[] = {171.28, 0.9066, 245.35, 0.9409};
static const char *const sp_apps_4[] = {"hospital_spect"};
static const double sp_lines_5[] = {255.134, 0.0211, 391.698, 0.6494};
static const char *const sp_apps_5[] = {"research", "calibration_extended"};
static const double sp_lines_6[] = {511, 1.996};
static const char *const sp_apps_6[] = {"hospital_pet"};
static const double sp_lines_7[] = {158.97, 0.8325, 528.96, 0.0132};
static const char *const sp_apps_7[] = {"hospital_spect"};
static const double sp_lines_8[] = {511, 0.454, 602.7, 0.629, 723, 0.104, 1691, 0.112};
static const char *const sp_apps_8[] = {"hospital_pet", "research"};
static const double sp_lines_9[] = {27.202, 0.397, 27.4726, 0.74, 35.4919, 0.0667};
static const char *const sp_apps_9[] = {"hospital_spect"};
static const double sp_lines_10[] = {176.314, 0.0682, 380.452, 0.0152, 427.874, 0.2955, 463.365, 0.1048, 600.597, 0.1776, 606.713, 0.0502, 635.95, 0.1132, 671.441, 0.01783};
static const char *const sp_apps_10[] = {"nuclear_electronics", "research"};
static const double sp_lines_11[] = {29.459, 0.201, 29.779, 0.372, 39.578, 0.0742};
static const char *const sp_apps_11[] = {"nuclear_electronics", "research"};
static const double sp_lines_12[] = {80.185, 0.02607, 284.305, 0.0606, 364.489, 0.812, 636.989, 0.0726, 722.911, 0.01796};
static const char *const sp_apps_12[] = {"hospital_spect", "nuclear_electronics", "scene_mixed"};
static const double sp_lines_13[] = {80.99, 0.33, 276.4, 0.0716, 302.85, 0.1833, 356.02, 0.6205, 383.85, 0.0894};
static const char *const sp_apps_13[] = {"nuclear_electronics", "research", "calibration_extended", "scene_mixed"};
static const double sp_lines_14[] = {81, 0.38};
static const char *const sp_apps_14[] = {"hospital_spect", "nuclear_electronics"};
static const double sp_lines_15[] = {563.243, 0.0837, 569.327, 0.1538, 604.72, 0.9765, 795.83, 0.855, 801.945, 0.087, 1365.186, 0.03017};
static const char *const sp_apps_15[] = {"nuclear_electronics", "research"};
static const double sp_lines_16[] = {661.66, 0.851};
static const char *const sp_apps_16[] = {"calibration_basic", "nuclear_electronics", "industrial_radiography", "research", "scene_mixed"};
static const double sp_lines_17[] = {165.8575, 0.799};
static const char *const sp_apps_17[] = {"research", "calibration_extended"};
static const double sp_lines_18[] = {511, 1.996};
static const char *const sp_apps_18[] = {"hospital_pet"};
static const double sp_lines_19[] = {145.4433, 0.4829};
static const char *const sp_apps_19[] = {"nuclear_electronics", "research", "scene_mixed"};
static const double sp_lines_20[] = {80.12, 0.0152, 133.515, 0.1109, 696.505, 0.01342};
static const char *const sp_apps_20[] = {"nuclear_electronics"};
static const double sp_lines_21[] = {121.78, 0.2837, 244.7, 0.0751, 344.28, 0.2658, 411.12, 0.0223, 778.9, 0.1296, 964.08, 0.1462, 1085.8, 0.1016, 1112.1, 0.1356, 1408.01, 0.2085};
static const char *const sp_apps_21[] = {"research", "nuclear_electronics", "calibration_extended"};
static const double sp_lines_22[] = {69.67301, 0.0473, 103.18007, 0.293};
static const char *const sp_apps_22[] = {"hospital_spect"};
static const double sp_lines_23[] = {123.0706, 0.404, 247.9288, 0.0689, 591.755, 0.0495, 692.4205, 0.0179, 723.3014, 0.2005, 756.802, 0.0453, 873.1834, 0.1217, 996.262, 0.105, 1004.725, 0.1785, 1274.429, 0.349, 1596.4804, 0.01783};
static const char *const sp_apps_23[] = {"research", "nuclear_electronics", "calibration_extended"};
static const double sp_lines_24[] = {45.299, 0.0131, 60.0086, 0.0122, 86.5479, 0.307, 105.3083, 0.211};
static const char *const sp_apps_24[] = {"nuclear_electronics", "research"};
static const double sp_lines_25[] = {511, 1.998};
static const char *const sp_apps_25[] = {"hospital_pet"};
static const double sp_lines_26[] = {80.5725, 0.1266, 184.4107, 0.725, 215.871, 0.0266, 280.463, 0.2954, 300.741, 0.0373, 365.768, 0.0246, 410.956, 0.1135, 451.54, 0.02915, 464.798, 0.0125, 529.825, 0.094, 570.995, 0.0543};
static const char *const sp_apps_26[] = {"research", "calibration_extended"};
static const double sp_lines_27[] = {63.12, 0.44, 109.78, 0.175, 130.52, 0.113, 177.21, 0.222, 197.96, 0.358, 307.74, 0.1};
static const char *const sp_apps_27[] = {"industrial_radiography", "calibration_extended", "research"};
static const double sp_lines_28[] = {84.25, 0.0248};
static const char *const sp_apps_28[] = {"industrial_radiography"};
static const double sp_lines_29[] = {112.95, 0.066, 208.37, 0.11};
static const char *const sp_apps_29[] = {"hospital_spect"};
static const double sp_lines_30[] = {511, 1.9346};
static const char *const sp_apps_30[] = {"hospital_pet"};
static const double sp_lines_31[] = {205.79, 0.0331, 295.9565, 0.2871, 308.45507, 0.297, 316.50618, 0.8286, 468.06885, 0.4784, 484.5751, 0.0319, 588.581, 0.04522, 604.41105, 0.08216, 612.46215, 0.0534};
static const char *const sp_apps_31[] = {"industrial_radiography", "nuclear_electronics", "hospital_spect", "research"};
static const double sp_lines_32[] = {68.89, 0.27, 70.82, 0.458, 80.32, 0.155, 82.48, 0.0455, 135.34, 0.02605, 167.43, 0.1};
static const char *const sp_apps_32[] = {"hospital_spect"};
static const double sp_lines_33[] = {279.195, 0.815};
static const char *const sp_apps_33[] = {"research", "calibration_extended"};
static const double sp_lines_34[] = {569.698, 0.9776, 1063.656, 0.7458, 1770.228, 0.0687};
static const char *const sp_apps_34[] = {"research", "calibration_extended"};
static const double sp_lines_35[] = {46.54, 0.0425};
static const char *const sp_apps_35[] = {"natural_background", "research"};
static const double sp_lines_36[] = {609.31, 0.461, 1120.29, 0.1492, 1764.49, 0.154};
static const char *const sp_apps_36[] = {"natural_background", "nuclear_electronics", "scene_mixed"};
static const double sp_lines_37[] = {295.22, 0.184, 351.93, 0.356};
static const char *const sp_apps_37[] = {"natural_background", "nuclear_electronics", "scene_mixed"};
static const double sp_lines_38[] = {186.21, 0.0359};
static const char *const sp_apps_38[] = {"natural_background", "nuclear_electronics"};
static const double sp_lines_39[] = {511, 1.798, 1274.54, 0.9994};
static const char *const sp_apps_39[] = {"nuclear_electronics", "research", "scene_mixed"};
static const double sp_lines_40[] = {238.63, 0.433, 277.35, 0.0631, 338.32, 0.1127, 510.77, 0.226, 583.19, 0.845, 727.33, 0.0658, 860.56, 0.1242, 911.2, 0.258, 968.97, 0.158, 2614.51, 0.99};
static const char *const sp_apps_40[] = {"calibration_basic", "natural_background", "research", "scene_mixed"};
static const double sp_lines_41[] = {59.54, 0.359};
static const char *const sp_apps_41[] = {"calibration_basic", "nuclear_electronics", "calibration_extended", "scene_mixed"};
static const double sp_lines_42[] = {1368.626, 0.999935, 2754.007, 0.99872};
static const char *const sp_apps_42[] = {"research", "nuclear_electronics", "scene_mixed"};
static const double sp_lines_43[] = {1460.82, 0.1066};
static const char *const sp_apps_43[] = {"natural_background", "nuclear_electronics", "research", "scene_mixed"};
static const double sp_lines_44[] = {889.271, 0.999833, 1120.537, 0.99986};
static const char *const sp_apps_44[] = {"research"};
static const double sp_lines_45[] = {320.0835, 0.0987};
static const char *const sp_apps_45[] = {"research", "hospital_spect", "calibration_extended", "scene_mixed"};
static const double sp_lines_46[] = {834.85, 0.9998};
static const char *const sp_apps_46[] = {"nuclear_electronics", "research", "scene_mixed"};
static const double sp_lines_47[] = {846.7638, 0.999399, 977.363, 0.01422, 1037.8333, 0.1403, 1175.0878, 0.02249, 1238.2736, 0.6641, 1360.196, 0.0428, 1771.327, 0.1545, 2015.176, 0.03017, 2034.752, 0.07741, 2598.438, 0.1696};
static const char *const sp_apps_47[] = {"research"};
static const double sp_lines_48[] = {846.7638, 0.9885, 1810.726, 0.269, 2113.092, 0.142};
static const char *const sp_apps_48[] = {"research", "nuclear_electronics"};
static const double sp_lines_49[] = {122.06, 0.856, 136.47, 0.1068};
static const char *const sp_apps_49[] = {"calibration_basic", "nuclear_electronics", "research", "calibration_extended", "scene_mixed"};
static const double sp_lines_50[] = {511, 0.3, 810.759, 0.9945};
static const char *const sp_apps_50[] = {"research"};
static const double sp_lines_51[] = {192.349, 0.0292, 1099.245, 0.5659, 1291.59, 0.4321};
static const char *const sp_apps_51[] = {"research"};
static const double sp_lines_52[] = {1173.23, 0.9997, 1332.49, 0.9999};
static const char *const sp_apps_52[] = {"calibration_basic", "nuclear_electronics", "industrial_radiography", "research", "scene_mixed"};
static const double sp_lines_53[] = {511, 0.3572, 1345.77, 0.00475};
static const char *const sp_apps_53[] = {"hospital_pet", "research"};
static const double sp_lines_54[] = {511, 0.0284, 1115.539, 0.506};
static const char *const sp_apps_54[] = {"research", "nuclear_electronics"};
static const double sp_lines_55[] = {833.5324, 0.059, 1039.22, 0.37, 1333.112, 0.0117, 1918.329, 0.0199, 2189.616, 0.053, 2422.525, 0.0188, 2751.835, 0.227};
static const char *const sp_apps_55[] = {"research", "hospital_pet"};
static const double sp_lines_56[] = {91.265, 0.0307, 93.31, 0.378, 184.576, 0.209, 208.95, 0.0237, 300.217, 0.168, 393.527, 0.0466};
static const char *const sp_apps_56[] = {"hospital_spect"};
static const double sp_lines_57[] = {511, 1.7828, 1077.34, 0.0322};
static const char *const sp_apps_57[] = {"hospital_pet"};
static const double sp_lines_58[] = {66.0518, 0.01112, 96.734, 0.0342, 121.1155, 0.172, 136.0001, 0.582, 198.606, 0.0148, 264.6576, 0.589, 279.5422, 0.2499, 303.9236, 0.01316, 400.6572, 0.1147};
static const char *const sp_apps_58[] = {"industrial_radiography", "nuclear_electronics", "research"};
static const double sp_lines_59[] = {511, 1.908, 776.5, 0.151};
static const char *const sp_apps_59[] = {"hospital_pet"};
static const double sp_lines_60[] = {514.0048, 0.985};
static const char *const sp_apps_60[] = {"research", "nuclear_electronics", "calibration_extended"};
static const double sp_lines_61[] = {898.036, 0.939, 1836.052, 0.9938};
static const char *const sp_apps_61[] = {"research"};
static const double sp_lines_62[] = {511, 0.4548, 909.15, 0.9904};
static const char *const sp_apps_62[] = {"hospital_pet", "research"};
static const double sp_lines_63[] = {702.639, 0.99815, 871.114, 0.99892};
static const char *const sp_apps_63[] = {"research", "nuclear_electronics"};
static const double sp_lines_64[] = {765.803, 0.99808};
static const char *const sp_apps_64[] = {"research", "nuclear_electronics", "scene_mixed"};
static const double sp_lines_65[] = {140.511, 0.885};
static const char *const sp_apps_65[] = {"hospital_spect"};

const sp_lib_entry_t sp_lib_entries[] = {
    {"103Ru", 2, sp_lines_0, sp_apps_0, 2},
    {"106Ru", 3, sp_lines_1, sp_apps_1, 1},
    {"109Cd", 1, sp_lines_2, sp_apps_2, 3},
    {"110mAg", 15, sp_lines_3, sp_apps_3, 2},
    {"111In", 2, sp_lines_4, sp_apps_4, 1},
    {"113Sn", 2, sp_lines_5, sp_apps_5, 2},
    {"11C", 1, sp_lines_6, sp_apps_6, 1},
    {"123I", 2, sp_lines_7, sp_apps_7, 1},
    {"124I", 4, sp_lines_8, sp_apps_8, 2},
    {"125I", 3, sp_lines_9, sp_apps_9, 1},
    {"125Sb", 8, sp_lines_10, sp_apps_10, 2},
    {"129I", 3, sp_lines_11, sp_apps_11, 2},
    {"131I", 5, sp_lines_12, sp_apps_12, 3},
    {"133Ba", 5, sp_lines_13, sp_apps_13, 4},
    {"133Xe", 1, sp_lines_14, sp_apps_14, 2},
    {"134Cs", 6, sp_lines_15, sp_apps_15, 2},
    {"137Cs", 1, sp_lines_16, sp_apps_16, 5},
    {"139Ce", 1, sp_lines_17, sp_apps_17, 2},
    {"13N", 1, sp_lines_18, sp_apps_18, 1},
    {"141Ce", 1, sp_lines_19, sp_apps_19, 3},
    {"144Ce", 3, sp_lines_20, sp_apps_20, 1},
    {"152Eu", 9, sp_lines_21, sp_apps_21, 3},
    {"153Sm", 2, sp_lines_22, sp_apps_22, 1},
    {"154Eu", 11, sp_lines_23, sp_apps_23, 3},
    {"155Eu", 4, sp_lines_24, sp_apps_24, 2},
    {"15O", 1, sp_lines_25, sp_apps_25, 1},
    {"166mHo", 11, sp_lines_26, sp_apps_26, 2},
    {"169Yb", 6, sp_lines_27, sp_apps_27, 3},
    {"170Tm", 1, sp_lines_28, sp_apps_28, 1},
    {"177Lu", 2, sp_lines_29, sp_apps_29, 1},
    {"18F", 1, sp_lines_30, sp_apps_30, 1},
    {"192Ir", 9, sp_lines_31, sp_apps_31, 4},
    {"201Tl", 6, sp_lines_32, sp_apps_32, 1},
    {"203Hg", 1, sp_lines_33, sp_apps_33, 2},
    {"207Bi", 3, sp_lines_34, sp_apps_34, 2},
    {"210Pb", 1, sp_lines_35, sp_apps_35, 2},
    {"214Bi", 3, sp_lines_36, sp_apps_36, 3},
    {"214Pb", 2, sp_lines_37, sp_apps_37, 3},
    {"226Ra", 1, sp_lines_38, sp_apps_38, 2},
    {"22Na", 2, sp_lines_39, sp_apps_39, 3},
    {"232Th", 10, sp_lines_40, sp_apps_40, 4},
    {"241Am", 1, sp_lines_41, sp_apps_41, 4},
    {"24Na", 2, sp_lines_42, sp_apps_42, 3},
    {"40K", 1, sp_lines_43, sp_apps_43, 4},
    {"46Sc", 2, sp_lines_44, sp_apps_44, 1},
    {"51Cr", 1, sp_lines_45, sp_apps_45, 4},
    {"54Mn", 1, sp_lines_46, sp_apps_46, 3},
    {"56Co", 10, sp_lines_47, sp_apps_47, 1},
    {"56Mn", 3, sp_lines_48, sp_apps_48, 2},
    {"57Co", 2, sp_lines_49, sp_apps_49, 5},
    {"58Co", 2, sp_lines_50, sp_apps_50, 1},
    {"59Fe", 3, sp_lines_51, sp_apps_51, 1},
    {"60Co", 2, sp_lines_52, sp_apps_52, 5},
    {"64Cu", 2, sp_lines_53, sp_apps_53, 2},
    {"65Zn", 2, sp_lines_54, sp_apps_54, 2},
    {"66Ga", 7, sp_lines_55, sp_apps_55, 2},
    {"67Ga", 6, sp_lines_56, sp_apps_56, 1},
    {"68Ga", 2, sp_lines_57, sp_apps_57, 1},
    {"75Se", 9, sp_lines_58, sp_apps_58, 3},
    {"82Rb", 2, sp_lines_59, sp_apps_59, 1},
    {"85Sr", 1, sp_lines_60, sp_apps_60, 3},
    {"88Y", 2, sp_lines_61, sp_apps_61, 1},
    {"89Zr", 2, sp_lines_62, sp_apps_62, 2},
    {"94Nb", 2, sp_lines_63, sp_apps_63, 2},
    {"95Nb", 1, sp_lines_64, sp_apps_64, 3},
    {"99mTc", 1, sp_lines_65, sp_apps_65, 1}
};
const int sp_lib_entries_count = 66;

const double sp_shared_lines_keV[] = {511};
const int sp_shared_lines_count = 1;

static const double sp_exclude_0[] = {80.185};
static const double sp_exclude_1[] = {511};
const sp_exclude_entry_t sp_exclude_entries[] = {
    {"131I", 1, sp_exclude_0},
    {"22Na", 1, sp_exclude_1}
};
const int sp_exclude_entries_count = 2;

const char *const sp_default_applications[] = {"calibration_basic", "nuclear_electronics", "industrial_radiography", "hospital_spect", "hospital_pet", "research", "natural_background", "calibration_extended", "scene_mixed"};
const int sp_default_applications_count = 9;

/* ---------------- src/sp_core.c ---------------- */

/* 通用数值工具、上下文、稀疏矩阵与核素库视图。 */


#define SP_K2 5.545177444479562

void *sp_malloc(size_t n) { return malloc(n ? n : 1); }
void *sp_calloc(size_t n, size_t size) { return calloc(n ? n : 1, size ? size : 1); }
void sp_free(void *p) { free(p); }

char *sp_strdup(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = (char *)sp_malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

double sp_clip(double v, double lo, double hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

double sp_polyval(const double *coef, int deg, double x)
{
    double y = coef[0];
    for (int k = 1; k <= deg; ++k) y = y * x + coef[k];
    return y;
}

sp_status_t sp_matrix_inverse(const double *a, int n, double *inv)
{
    if (!a || !inv || n <= 0) return SP_ERR_INVALID_ARG;
    double *m = (double *)sp_malloc((size_t)n * 2 * n * sizeof(double));
    if (!m) return SP_ERR_NO_MEMORY;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) m[i * 2 * n + j] = a[i * n + j];
        for (int j = 0; j < n; ++j) m[i * 2 * n + n + j] = (i == j) ? 1.0 : 0.0;
    }
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r)
            if (fabs(m[r * 2 * n + c]) > fabs(m[piv * 2 * n + c])) piv = r;
        if (fabs(m[piv * 2 * n + c]) < 1e-14) {
            sp_free(m);
            return SP_ERR_NOT_CONVERGED;
        }
        if (piv != c)
            for (int j = 0; j < 2 * n; ++j) {
                double t = m[c * 2 * n + j];
                m[c * 2 * n + j] = m[piv * 2 * n + j];
                m[piv * 2 * n + j] = t;
            }
        double d = m[c * 2 * n + c];
        for (int j = 0; j < 2 * n; ++j) m[c * 2 * n + j] /= d;
        for (int r = 0; r < n; ++r) {
            if (r == c) continue;
            double f = m[r * 2 * n + c];
            if (f == 0.0) continue;
            for (int j = 0; j < 2 * n; ++j)
                m[r * 2 * n + j] -= f * m[c * 2 * n + j];
        }
    }
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) inv[i * n + j] = m[i * 2 * n + n + j];
    sp_free(m);
    return SP_OK;
}

sp_status_t sp_linear_solve(double *a, double *b, int n, double *out)
{
    if (!a || !b || !out || n <= 0) return SP_ERR_INVALID_ARG;
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r)
            if (fabs(a[r * n + c]) > fabs(a[piv * n + c])) piv = r;
        if (fabs(a[piv * n + c]) < 1e-14) return SP_ERR_NOT_CONVERGED;
        if (piv != c) {
            for (int j = 0; j < n; ++j) {
                double t = a[c * n + j];
                a[c * n + j] = a[piv * n + j];
                a[piv * n + j] = t;
            }
            double t = b[c]; b[c] = b[piv]; b[piv] = t;
        }
        for (int r = c + 1; r < n; ++r) {
            double f = a[r * n + c] / a[c * n + c];
            if (f == 0.0) continue;
            for (int j = c; j < n; ++j) a[r * n + j] -= f * a[c * n + j];
            b[r] -= f * b[c];
        }
    }
    for (int i = n - 1; i >= 0; --i) {
        double s = b[i];
        for (int j = i + 1; j < n; ++j) s -= a[i * n + j] * out[j];
        out[i] = s / a[i * n + i];
    }
    return SP_OK;
}

/* 多项式拟合先在归一化变量 t=(x-xm)/xs 上做最小二乘，再把降幂系数
   展开回原始 x，避免 x 达到 3000 keV 时三次项条件数过大。 */
sp_status_t sp_polyfit(const double *x, const double *y, int n, int deg,
                       double *coef)
{
    if (!x || !y || !coef || n < deg + 1 || deg < 0 || deg > 6)
        return SP_ERR_INVALID_ARG;
    double xmin = x[0], xmax = x[0];
    for (int i = 1; i < n; ++i) {
        if (x[i] < xmin) xmin = x[i];
        if (x[i] > xmax) xmax = x[i];
    }
    double xm = 0.5 * (xmin + xmax);
    double xs = 0.5 * (xmax - xmin);
    if (xs < 1e-12) xs = 1.0;
    int m = deg + 1;
    double *v = (double *)sp_calloc((size_t)n * m, sizeof(double));
    double *ata = (double *)sp_calloc((size_t)m * m, sizeof(double));
    double *aty = (double *)sp_calloc((size_t)m, sizeof(double));
    double *ata_copy = (double *)sp_malloc((size_t)m * m * sizeof(double));
    double *c = (double *)sp_calloc((size_t)m, sizeof(double));
    if (!v || !ata || !aty || !ata_copy || !c) {
        sp_free(v); sp_free(ata); sp_free(aty); sp_free(ata_copy); sp_free(c);
        return SP_ERR_NO_MEMORY;
    }
    for (int i = 0; i < n; ++i) {
        double t = (x[i] - xm) / xs;
        for (int j = 0; j < m; ++j) v[i * m + j] = pow(t, (double)(deg - j));
    }
    for (int j = 0; j < m; ++j) {
        for (int k = 0; k < m; ++k) {
            double s = 0.0;
            for (int i = 0; i < n; ++i) s += v[i * m + j] * v[i * m + k];
            ata[j * m + k] = s;
        }
        double s = 0.0;
        for (int i = 0; i < n; ++i) s += v[i * m + j] * y[i];
        aty[j] = s;
    }
    memcpy(ata_copy, ata, (size_t)m * m * sizeof(double));
    sp_status_t st = sp_linear_solve(ata_copy, aty, m, c);
    if (st != SP_OK) {
        sp_free(v); sp_free(ata); sp_free(aty); sp_free(ata_copy); sp_free(c);
        return st;
    }
    double alpha = 1.0 / xs, beta = -xm / xs;
    double p[8] = {0.0}, q[8];
    int cur = -1;
    for (int k = 0; k < m; ++k) {
        for (int j = 0; j < 8; ++j) q[j] = 0.0;
        for (int j = 0; j <= cur; ++j) {
            q[j] += p[j] * alpha;
            q[j + 1] += p[j] * beta;
        }
        ++cur;
        q[cur] += c[k];
        for (int j = 0; j < 8; ++j) p[j] = q[j];
    }
    for (int j = 0; j < m; ++j) coef[j] = p[j];
    sp_free(v); sp_free(ata); sp_free(aty); sp_free(ata_copy); sp_free(c);
    return SP_OK;
}

/* ------------------------------ 峰形与分辨率 */

double sp_pearson4_shape(double x, double mu, double a, double nu,
                         double m, double asym_eps)
{
    double xi = (x - mu) / a;
    double y = pow(1.0 + xi * xi, -m);
    y *= (1.0 - asym_eps * atan(xi));
    y *= exp(-nu * atan(xi));
    return y > 0.0 ? y : 0.0;
}

/* 与 physics.width_factor 一致：在 xi∈[-10,10] 上取 20001 点求半高宽。 */
double sp_width_factor(double nu, double m, double asym_eps)
{
    const int n = 20001;
    const double step = 20.0 / (n - 1);
    double *y = (double *)sp_malloc((size_t)n * sizeof(double));
    if (!y) return 2.0 * sqrt(pow(2.0, 1.0 / m) - 1.0);
    double ymax = 0.0;
    for (int i = 0; i < n; ++i) {
        double xi = -10.0 + i * step;
        y[i] = sp_pearson4_shape(xi, 0.0, 1.0, nu, m, asym_eps);
        if (y[i] > ymax) ymax = y[i];
    }
    double half = 0.5 * ymax;
    int first = -1, last = -1;
    for (int i = 0; i < n; ++i) {
        if (y[i] >= half) { first = i; break; }
    }
    for (int i = n - 1; i >= 0; --i) {
        if (y[i] >= half) { last = i; break; }
    }
    double w;
    if (first < 0 || last <= first || first == 0 || last == n - 1) {
        w = 2.0 * sqrt(pow(2.0, 1.0 / m) - 1.0);
    } else {
        double xl = -10.0 + (first - 1) * step
                    + step * (half - y[first - 1]) / (y[first] - y[first - 1]);
        double xr = -10.0 + last * step
                    + step * (y[last] - half) / (y[last] - y[last + 1]);
        w = xr - xl;
    }
    sp_free(y);
    return w > 1e-9 ? w : 2.0 * sqrt(pow(2.0, 1.0 / m) - 1.0);
}

double sp_fwhm2(const sp_context_t *ctx, double E_keV)
{
    const sp_config_t *c = &ctx->cfg;
    double e = E_keV > 0.0 ? E_keV : 0.0;
    double v;
    if (e <= ctx->e1)
        v = ctx->cf * e + c->noise_fwhm_keV_low * c->noise_fwhm_keV_low
            + ctx->alow2 * e * e;
    else if (e <= ctx->e2)
        v = ctx->f1sq + ctx->s1 * (e - ctx->e1);
    else if (e <= ctx->e3)
        v = ctx->f2sq + ctx->s2 * (e - ctx->e2);
    else
        v = ctx->f3sq + (ctx->s2 + ctx->cf) * (e - ctx->e3);
    return v > 0.01 ? v : 0.01;
}

double sp_fwhm(const sp_context_t *ctx, double E_keV)
{
    return sqrt(sp_fwhm2(ctx, E_keV));
}

double sp_eff(const sp_context_t *ctx, double E_keV)
{
    const double *coef = NULL;
    double ref = 100.0;
    if (ctx->cal && ctx->cal->eff_valid) {
        coef = ctx->cal->eff_poly;
        ref = ctx->cal->eff_ref_keV;
    } else if (ctx->eff_loaded) {
        coef = ctx->eff_poly;
        ref = ctx->eff_ref_keV;
    }
    if (!coef) return 1.0;
    double e = E_keV < 1.0 ? 1.0 : E_keV;
    return exp(sp_polyval(coef, 3, log(e / ref)));
}

double sp_context_fwhm(const sp_context_t *ctx, double E_keV)
{
    return ctx ? sp_fwhm(ctx, E_keV) : 0.0;
}

double sp_context_calibrated_fwhm(const sp_context_t *ctx, double E_keV)
{
    if (!ctx || !ctx->cal || ctx->cal->n_points <= 0)
        return sp_context_fwhm(ctx, E_keV);
    const sp_calibration_t *cal = ctx->cal;
    const double e = E_keV > 0.0 ? E_keV : 0.0;
    double a = sp_clip(sp_polyval(cal->shape_a, 3, e), 0.8, 200.0);
    double nu = sp_clip(sp_polyval(cal->shape_nu, 1, e), 0.0, 5.0);
    double mm = sp_clip(sp_polyval(cal->shape_m, 1, e), 1.7, 40.0);
    return a * sp_width_factor(nu, mm, 0.0);
}

double sp_context_eff(const sp_context_t *ctx, double E_keV)
{
    return ctx ? sp_eff(ctx, E_keV) : 1.0;
}

/* ------------------------------ 谱重采样与平滑 */

sp_status_t sp_spectrum_to_axis(const sp_context_t *ctx,
                                const sp_spectrum_t *spec, double *out)
{
    if (!ctx || !spec || !out || !spec->channel || !spec->count || spec->n <= 0)
        return SP_ERR_INVALID_ARG;
    int N = ctx->cfg.n_channels;
    int direct = (spec->n == N);
    if (direct)
        for (int i = 0; i < N; ++i)
            if (spec->channel[i] != i) { direct = 0; break; }
    if (direct) {
        memcpy(out, spec->count, (size_t)N * sizeof(double));
        return SP_OK;
    }
    if (spec->n == 1) {
        for (int i = 0; i < N; ++i) out[i] = spec->count[0];
        return SP_OK;
    }
    for (int i = 0; i < N; ++i) {
        double x = (double)i;
        if (x <= spec->channel[0]) { out[i] = spec->count[0]; continue; }
        if (x >= spec->channel[spec->n - 1]) {
            out[i] = spec->count[spec->n - 1]; continue;
        }
        int lo = 0, hi = spec->n - 1;
        while (hi - lo > 1) {
            int mid = (lo + hi) / 2;
            if (spec->channel[mid] <= x) lo = mid; else hi = mid;
        }
        double dx = (double)(spec->channel[hi] - spec->channel[lo]);
        double t = dx > 0.0 ? (x - spec->channel[lo]) / dx : 0.0;
        out[i] = spec->count[lo] + t * (spec->count[hi] - spec->count[lo]);
    }
    return SP_OK;
}

void sp_gauss_smooth(const double *x, int n, double sigma, double *out)
{
    if (!x || !out || n <= 0) return;
    if (sigma <= 0.0) { memcpy(out, x, (size_t)n * sizeof(double)); return; }
    int r = (int)ceil(3.0 * sigma);
    if (r < 1) r = 1;
    double *w = (double *)sp_malloc((size_t)(2 * r + 1) * sizeof(double));
    if (!w) { memcpy(out, x, (size_t)n * sizeof(double)); return; }
    double s = 0.0;
    for (int k = -r; k <= r; ++k) {
        w[k + r] = exp(-0.5 * pow((double)k / sigma, 2.0));
        s += w[k + r];
    }
    for (int k = 0; k < 2 * r + 1; ++k) w[k] /= s;
    for (int i = 0; i < n; ++i) {
        double acc = 0.0;
        for (int k = -r; k <= r; ++k) {
            int j = i + k;
            if (j < 0) j = -j;
            if (j >= n) j = 2 * n - 2 - j;
            if (j < 0) j = 0;
            if (j >= n) j = n - 1;
            acc += w[k + r] * x[j];
        }
        out[i] = acc;
    }
    sp_free(w);
}

/* ------------------------------ LM 拟合 */

sp_status_t sp_lm_fit(sp_model_fn fn, const void *data, double *q, int nq,
                      const double *lb, const double *ub, int nr,
                      int max_iter, double *chi2_red, double *cov_diag)
{
    if (!fn || !q || !lb || !ub || nq <= 0 || nr <= 0)
        return SP_ERR_INVALID_ARG;
    double *r = (double *)sp_malloc((size_t)nr * sizeof(double));
    double *rtry = (double *)sp_malloc((size_t)nr * sizeof(double));
    double *jac = (double *)sp_calloc((size_t)nr * nq, sizeof(double));
    double *h = (double *)sp_calloc((size_t)nq * nq, sizeof(double));
    double *g = (double *)sp_calloc((size_t)nq, sizeof(double));
    double *hwork = (double *)sp_malloc((size_t)nq * nq * sizeof(double));
    double *delta = (double *)sp_malloc((size_t)nq * sizeof(double));
    double *qtry = (double *)sp_malloc((size_t)nq * sizeof(double));
    if (!r || !rtry || !jac || !h || !g || !hwork || !delta || !qtry) {
        sp_free(r); sp_free(rtry); sp_free(jac); sp_free(h); sp_free(g);
        sp_free(hwork); sp_free(delta); sp_free(qtry);
        return SP_ERR_NO_MEMORY;
    }
    fn(q, nq, data, r, nr);
    double cost = 0.0;
    for (int i = 0; i < nr; ++i) cost += r[i] * r[i];
    double lambda = 1e-3;
    for (int it = 0; it < max_iter; ++it) {
        for (int j = 0; j < nq; ++j) {
            double step = 1e-4 * (1.0 + fabs(q[j]));
            double save = q[j];
            q[j] = save + step;
            fn(q, nq, data, rtry, nr);
            for (int i = 0; i < nr; ++i)
                jac[i * nq + j] = rtry[i];
            q[j] = save - step;
            fn(q, nq, data, rtry, nr);
            for (int i = 0; i < nr; ++i)
                jac[i * nq + j] = (jac[i * nq + j] - rtry[i]) / (2.0 * step);
            q[j] = save;
        }
        for (int j = 0; j < nq; ++j) {
            double s = 0.0;
            for (int i = 0; i < nr; ++i) s += jac[i * nq + j] * r[i];
            g[j] = -s;
            for (int k = 0; k < nq; ++k) {
                s = 0.0;
                for (int i = 0; i < nr; ++i)
                    s += jac[i * nq + j] * jac[i * nq + k];
                h[j * nq + k] = s;
            }
        }
        int accepted = 0;
        for (int trial = 0; trial < 12; ++trial) {
            for (int j = 0; j < nq; ++j) {
                for (int k = 0; k < nq; ++k)
                    hwork[j * nq + k] = h[j * nq + k]
                        + ((j == k) ? lambda * (h[j * nq + j] + 1e-9) : 0.0);
                delta[j] = g[j];
            }
            if (sp_linear_solve(hwork, delta, nq, delta) != SP_OK) {
                lambda *= 10.0;
                continue;
            }
            for (int j = 0; j < nq; ++j)
                qtry[j] = sp_clip(q[j] + delta[j], lb[j], ub[j]);
            fn(qtry, nq, data, rtry, nr);
            double c2 = 0.0;
            for (int i = 0; i < nr; ++i) c2 += rtry[i] * rtry[i];
            if (c2 < cost) {
                double dmax = 0.0;
                for (int j = 0; j < nq; ++j) {
                    double d = fabs(qtry[j] - q[j]);
                    if (d > dmax) dmax = d;
                    q[j] = qtry[j];
                }
                memcpy(r, rtry, (size_t)nr * sizeof(double));
                double improve = cost - c2;
                cost = c2;
                lambda = fmax(lambda * 0.3, 1e-12);
                accepted = 1;
                if (improve < 1e-10 || dmax < 1e-9) { it = max_iter; }
                break;
            }
            lambda *= 10.0;
        }
        if (!accepted) break;
    }
    if (chi2_red) *chi2_red = cost / (double)(nr > nq ? nr - nq : 1);
    if (cov_diag) {
        for (int j = 0; j < nq; ++j) {
            for (int k = 0; k < nq; ++k) {
                double s = 0.0;
                for (int i = 0; i < nr; ++i)
                    s += jac[i * nq + j] * jac[i * nq + k];
                hwork[j * nq + k] = s + ((j == k) ? 1e-9 : 0.0);
            }
        }
        double *inv = (double *)sp_malloc((size_t)nq * nq * sizeof(double));
        if (inv && sp_matrix_inverse(hwork, nq, inv) == SP_OK)
            for (int j = 0; j < nq; ++j) cov_diag[j] = fmax(inv[j * nq + j], 0.0);
        else
            for (int j = 0; j < nq; ++j) cov_diag[j] = 0.0;
        sp_free(inv);
    }
    sp_free(r); sp_free(rtry); sp_free(jac); sp_free(h); sp_free(g);
    sp_free(hwork); sp_free(delta); sp_free(qtry);
    return SP_OK;
}

/* ------------------------------ 稀疏矩阵 */

sp_status_t sp_matrix_create(sp_matrix_t **out, int rows, int cols, size_t nnz)
{
    if (!out || rows <= 0 || cols <= 0) return SP_ERR_INVALID_ARG;
    sp_matrix_t *m = (sp_matrix_t *)sp_calloc(1, sizeof(sp_matrix_t));
    if (!m) return SP_ERR_NO_MEMORY;
    m->rows = rows; m->cols = cols; m->nnz = nnz;
    m->col_ptr = (int32_t *)sp_calloc((size_t)cols + 1, sizeof(int32_t));
    m->row_idx = (int32_t *)sp_malloc((nnz ? nnz : 1) * sizeof(int32_t));
    m->val = (float *)sp_malloc((nnz ? nnz : 1) * sizeof(float));
    m->row_ptr = (int32_t *)sp_calloc((size_t)rows + 1, sizeof(int32_t));
    m->col_idx = (int32_t *)sp_malloc((nnz ? nnz : 1) * sizeof(int32_t));
    m->val_t = (float *)sp_malloc((nnz ? nnz : 1) * sizeof(float));
    if (!m->col_ptr || !m->row_idx || !m->val || !m->row_ptr
        || !m->col_idx || !m->val_t) { sp_matrix_free(m); return SP_ERR_NO_MEMORY; }
    *out = m;
    return SP_OK;
}

void sp_matrix_mul(const sp_matrix_t *m, const double *x, double *out)
{
    int rows = m->rows;
    for (int i = 0; i < rows; ++i) out[i] = 0.0;
    for (int j = 0; j < m->cols; ++j) {
        double v = x[j];
        if (v == 0.0) continue;
        for (size_t k = (size_t)m->col_ptr[j]; k < (size_t)m->col_ptr[j + 1]; ++k)
            out[m->row_idx[k]] += (double)m->val[k] * v;
    }
}

void sp_matrix_tmul(const sp_matrix_t *m, const double *x, double *out)
{
    for (int j = 0; j < m->cols; ++j) {
        double s = 0.0;
        for (size_t k = (size_t)m->col_ptr[j]; k < (size_t)m->col_ptr[j + 1]; ++k)
            s += (double)m->val[k] * x[m->row_idx[k]];
        out[j] = s;
    }
}

sp_status_t sp_matrix_finalize_transpose(sp_matrix_t *m)
{
    if (!m) return SP_ERR_INVALID_ARG;
    for (int i = 0; i < m->rows + 1; ++i) m->row_ptr[i] = 0;
    for (size_t k = 0; k < m->nnz; ++k) ++m->row_ptr[m->row_idx[k] + 1];
    for (int i = 1; i <= m->rows; ++i) m->row_ptr[i] += m->row_ptr[i - 1];
    int32_t *pos = (int32_t *)sp_malloc((size_t)m->rows * sizeof(int32_t));
    if (!pos) return SP_ERR_NO_MEMORY;
    for (int i = 0; i < m->rows; ++i) pos[i] = m->row_ptr[i];
    for (int j = 0; j < m->cols; ++j)
        for (size_t k = (size_t)m->col_ptr[j]; k < (size_t)m->col_ptr[j + 1]; ++k) {
            int row = m->row_idx[k];
            size_t dst = (size_t)pos[row]++;
            m->col_idx[dst] = j;
            m->val_t[dst] = m->val[k];
        }
    sp_free(pos);
    return SP_OK;
}

/* ------------------------------ 核素库视图 */

static int app_match(const sp_lib_entry_t *e, const char *const *apps, int n)
{
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < e->n_apps; ++j)
            if (strcmp(apps[i], e->apps[j]) == 0) return 1;
    return 0;
}

static int line_excluded(const char *name, double E)
{
    for (int i = 0; i < sp_exclude_entries_count; ++i) {
        if (strcmp(sp_exclude_entries[i].name, name) != 0) continue;
        for (int j = 0; j < sp_exclude_entries[i].n_energies; ++j)
            if (fabs(E - sp_exclude_entries[i].energies[j]) < 1e-6) return 1;
    }
    return 0;
}

static int line_cmp(const void *a, const void *b)
{
    double x = ((const sp_lib_line_t *)a)->E_keV;
    double y = ((const sp_lib_line_t *)b)->E_keV;
    return (x > y) - (x < y);
}

sp_status_t sp_lib_view_build(const sp_context_t *ctx,
                              const char *const *apps, int n_apps,
                              sp_lib_view_t *out)
{
    if (!ctx || !out) return SP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    const char *const *use = apps;
    int nuse = n_apps;
    if (!use || nuse <= 0) {
        use = sp_default_applications;
        nuse = sp_default_applications_count;
    }
    const sp_lib_entry_t **entries = (const sp_lib_entry_t **)
        sp_calloc((size_t)sp_lib_entries_count, sizeof(sp_lib_entry_t *));
    char (*names)[SP_MAX_NAME] = (char (*)[SP_MAX_NAME])
        sp_calloc((size_t)sp_lib_entries_count, SP_MAX_NAME);
    sp_lib_line_t *lines = (sp_lib_line_t *)
        sp_calloc(4096, sizeof(sp_lib_line_t));
    if (!entries || !names || !lines) {
        sp_free(entries); sp_free(names); sp_free(lines);
        return SP_ERR_NO_MEMORY;
    }
    double emax = ctx->cfg.min_keV + ctx->cfg.bin_keV * ctx->cfg.n_channels;
    int nl = 0;
    for (int i = 0; i < sp_lib_entries_count; ++i) {
        const sp_lib_entry_t *e = &sp_lib_entries[i];
        if (!app_match(e, use, nuse)) continue;
        int col = out->n_nuclides;
        int added = 0;
        for (int k = 0; k < e->n_lines; ++k) {
            double E = e->lines[2 * k];
            double I = e->lines[2 * k + 1];
            if (E < ctx->cfg.low_energy_cutoff_keV || E > emax) continue;
            int skip = 0;
            for (int s = 0; s < sp_shared_lines_count; ++s)
                if (fabs(E - sp_shared_lines_keV[s]) < 1e-6) skip = 1;
            if (line_excluded(e->name, E)) skip = 1;
            if (skip) continue;
            lines[nl].E_keV = E;
            lines[nl].intensity = I;
            lines[nl].column = col;
            ++nl;
            ++added;
        }
        if (!added) continue;
        snprintf(names[col], SP_MAX_NAME, "%s", e->name);
        entries[col] = e;
        ++out->n_nuclides;
    }
    qsort(lines, (size_t)nl, sizeof(sp_lib_line_t), line_cmp);
    out->names = names;
    out->entries = entries;
    out->lines = lines;
    out->n_lines = nl;
    return SP_OK;
}

void sp_lib_view_free(sp_lib_view_t *view)
{
    if (!view) return;
    sp_free(view->names);
    sp_free((void *)view->entries);
    sp_free(view->lines);
    memset(view, 0, sizeof(*view));
}

int sp_lib_line_lower_bound(const sp_lib_line_t *lines, int n, double E)
{
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (lines[mid].E_keV < E) lo = mid + 1; else hi = mid;
    }
    return lo;
}

/* ------------------------------ 上下文 */

sp_status_t sp_config_default(sp_config_t *c)
{
    if (!c) return SP_ERR_INVALID_ARG;
    memset(c, 0, sizeof(*c));
    c->n_channels = 6000;
    c->min_keV = 0.0;
    c->bin_keV = 0.5;
    c->fano = 0.10;
    c->pair_energy_eV = 4.64;
    c->noise_fwhm_keV_low = 1.2;
    c->anchors_keV[0] = 59.54; c->anchors_keV[1] = 122.06; c->anchors_keV[2] = 661.66;
    c->anchors_relative_fwhm[0] = 0.06;
    c->anchors_relative_fwhm[1] = 0.05;
    c->anchors_relative_fwhm[2] = 0.01487;
    c->iterations = 220;
    c->smooth_sigma_channel = 0.55;
    c->prominence_fraction = 0.03;
    c->prominence_poisson_k = 3.0;
    c->min_energy_keV = 40.0;
    c->min_sigma = 12.0;
    c->area_systematic_fraction = 0.08;
    c->area_window_fwhm = 3.5;
    c->lam = 1.0;
    c->z_min = 3.0;
    c->corr_max = 0.98;
    c->resid_max = 4.0;
    c->missing_check = 0.4;
    c->k_window = 2.0;
    c->floor_keV = 1.0;
    c->visible_fraction = 0.08;
    c->n_artifact_windows = 3;
    c->artifact_windows_keV[0][0] = 70.0; c->artifact_windows_keV[0][1] = 78.0;
    c->artifact_windows_keV[1][0] = 82.0; c->artifact_windows_keV[1][1] = 88.0;
    c->artifact_windows_keV[2][0] = 508.0; c->artifact_windows_keV[2][1] = 514.0;
    c->low_energy_cutoff_keV = 40.0;
    c->chi2_max = 12.0;
    c->symmetric_m = 25.0;
    c->window_fwhm_low = 1.8;
    c->window_fwhm_high = 3.0;
    c->model_mismatch_fraction = 0.03;
    c->a_fit_range_keV[0] = 10.0;
    c->a_fit_range_keV[1] = 3000.0;
    c->a_fit_points = 64;
    return SP_OK;
}

sp_status_t sp_context_create(sp_context_t **out, const sp_config_t *cfg)
{
    if (!out) return SP_ERR_INVALID_ARG;
    sp_context_t *ctx = (sp_context_t *)sp_calloc(1, sizeof(sp_context_t));
    if (!ctx) return SP_ERR_NO_MEMORY;
    if (cfg) ctx->cfg = *cfg; else sp_config_default(&ctx->cfg);
    int N = ctx->cfg.n_channels;
    ctx->axis_keV = (double *)sp_malloc((size_t)N * sizeof(double));
    if (!ctx->axis_keV) { sp_free(ctx); return SP_ERR_NO_MEMORY; }
    for (int i = 0; i < N; ++i)
        ctx->axis_keV[i] = ctx->cfg.min_keV + (i + 0.5) * ctx->cfg.bin_keV;
    const sp_config_t *c = &ctx->cfg;
    ctx->cf = SP_K2 * c->fano * c->pair_energy_eV / 1000.0;
    ctx->e1 = c->anchors_keV[0];
    ctx->e2 = c->anchors_keV[1];
    ctx->e3 = c->anchors_keV[2];
    double f1 = ctx->e1 * c->anchors_relative_fwhm[0];
    double f2 = ctx->e2 * c->anchors_relative_fwhm[1];
    double f3 = ctx->e3 * c->anchors_relative_fwhm[2];
    ctx->f1sq = f1 * f1; ctx->f2sq = f2 * f2; ctx->f3sq = f3 * f3;
    ctx->alow2 = (ctx->f1sq - ctx->cf * ctx->e1
                  - c->noise_fwhm_keV_low * c->noise_fwhm_keV_low)
                 / (ctx->e1 * ctx->e1);
    ctx->s1 = (ctx->f2sq - ctx->f1sq) / (ctx->e2 - ctx->e1);
    ctx->s2 = (ctx->f3sq - ctx->f2sq) / (ctx->e3 - ctx->e2);
    ctx->width_factor_symmetric = sp_width_factor(0.0, c->symmetric_m, 0.0);
    ctx->eff_ref_keV = 100.0;
    *out = ctx;
    return SP_OK;
}

void sp_context_free(sp_context_t *ctx)
{
    if (!ctx) return;
    sp_calibration_free(ctx->cal);
    sp_free(ctx->axis_keV);
    sp_free(ctx);
}

sp_status_t sp_context_load_dir(sp_context_t *ctx, const char *model_dir)
{
    if (!ctx || !model_dir) return SP_ERR_INVALID_ARG;
    char path[1024];
    snprintf(path, sizeof(path), "%s/sp_efficiency.txt", model_dir);
    FILE *f = fopen(path, "r");
    if (!f) return SP_ERR_IO;
    double ref = 100.0, c[4] = {0.0};
    int got = fscanf(f, "%lf %lf %lf %lf %lf", &ref, &c[0], &c[1], &c[2], &c[3]);
    fclose(f);
    if (got != 5) return SP_ERR_IO;
    ctx->eff_ref_keV = ref;
    memcpy(ctx->eff_poly, c, sizeof(c));
    ctx->eff_loaded = 1;
    return SP_OK;
}

sp_status_t sp_context_adopt_calibration(sp_context_t *ctx,
                                         sp_calibration_t *cal)
{
    if (!ctx || !cal) return SP_ERR_INVALID_ARG;
    sp_calibration_free(ctx->cal);
    ctx->cal = cal;
    if (cal->eff_valid) {
        memcpy(ctx->eff_poly, cal->eff_poly, sizeof(cal->eff_poly));
        ctx->eff_ref_keV = cal->eff_ref_keV;
        ctx->eff_loaded = 1;
    }
    return SP_OK;
}

static sp_status_t sp_calibration_clone(const sp_calibration_t *src,
                                        sp_calibration_t **out)
{
    sp_calibration_t *d = (sp_calibration_t *)sp_calloc(1, sizeof(sp_calibration_t));
    if (!d) return SP_ERR_NO_MEMORY;
    *d = *src;
    d->response = NULL;
    if (src->response) {
        const sp_matrix_t *s = src->response;
        sp_matrix_t *m = NULL;
        sp_status_t st = sp_matrix_create(&m, s->rows, s->cols, s->nnz);
        if (st != SP_OK) { sp_free(d); return st; }
        memcpy(m->col_ptr, s->col_ptr, (size_t)(s->cols + 1) * sizeof(int32_t));
        memcpy(m->row_ptr, s->row_ptr, (size_t)(s->rows + 1) * sizeof(int32_t));
        memcpy(m->row_idx, s->row_idx, s->nnz * sizeof(int32_t));
        memcpy(m->col_idx, s->col_idx, s->nnz * sizeof(int32_t));
        memcpy(m->val, s->val, s->nnz * sizeof(float));
        memcpy(m->val_t, s->val_t, s->nnz * sizeof(float));
        d->response = m;
    }
    *out = d;
    return SP_OK;
}

sp_status_t sp_context_set_calibration(sp_context_t *ctx,
                                       const sp_calibration_t *calibration)
{
    if (!ctx || !calibration) return SP_ERR_INVALID_ARG;
    sp_calibration_t *copy = NULL;
    sp_status_t st = sp_calibration_clone(calibration, &copy);
    if (st != SP_OK) return st;
    st = sp_context_adopt_calibration(ctx, copy);
    if (st != SP_OK) sp_calibration_free(copy);
    return st;
}

const sp_calibration_t *sp_context_calibration(const sp_context_t *ctx)
{
    return ctx ? ctx->cal : NULL;
}

/* ---------------- src/sp_module.c ---------------- */

/* 统一调用入口与资源释放。刻度结果由上下文持有，response 只借用指针。 */


const char *sp_status_message(sp_status_t status)
{
    switch (status) {
    case SP_OK: return "成功";
    case SP_ERR_INVALID_ARG: return "参数无效";
    case SP_ERR_NO_MEMORY: return "内存不足";
    case SP_ERR_BAD_STATE: return "状态不正确";
    case SP_ERR_NOT_CONVERGED: return "未收敛";
    case SP_ERR_IO: return "文件读写失败";
    case SP_ERR_UNSUPPORTED: return "不支持的操作";
    case SP_ERR_NO_DATA: return "数据不足";
    default: return "未知错误";
    }
}

void sp_response_init(sp_response_t *r)
{
    if (!r) return;
    memset(r, 0, sizeof(*r));
    r->status = SP_OK;
    r->message = "";
}

sp_status_t sp_response_error(sp_response_t *r, sp_status_t code,
                              const char *message)
{
    if (!r) return code;
    r->status = code;
    r->message = message ? message : sp_status_message(code);
    return code;
}

sp_status_t sp_process(sp_module_t *module, const sp_request_t *request,
                       sp_response_t *response)
{
    if (!module || !request || !response) return SP_ERR_INVALID_ARG;
    sp_response_init(response);
    if (!module->process) return sp_response_error(response,
                                                   SP_ERR_BAD_STATE,
                                                   "模块没有处理函数");
    return module->process(module, request, response);
}

void sp_matrix_free(sp_matrix_t *matrix)
{
    if (!matrix) return;
    sp_free(matrix->col_ptr);
    sp_free(matrix->row_idx);
    sp_free(matrix->val);
    sp_free(matrix->row_ptr);
    sp_free(matrix->col_idx);
    sp_free(matrix->val_t);
    sp_free(matrix);
}

void sp_calibration_free(sp_calibration_t *calibration)
{
    if (!calibration) return;
    sp_matrix_free(calibration->response);
    sp_free(calibration);
}

void sp_peak_list_free(sp_peak_list_t *peaks)
{
    if (!peaks) return;
    sp_free(peaks->items);
    sp_free(peaks);
}

void sp_nuclide_list_free(sp_nuclide_list_t *nuclides)
{
    if (!nuclides) return;
    sp_free(nuclides->items);
    sp_free(nuclides->unexplained_peaks_keV);
    sp_free(nuclides->excluded_artifact_peaks_keV);
    sp_free(nuclides);
}

void sp_response_free(sp_response_t *response)
{
    if (!response) return;
    /* calibration 是上下文借出的只读视图，随 sp_context_free 释放。 */
    sp_peak_list_free(response->peaks);
    sp_free(response->deconvolved);
    sp_nuclide_list_free(response->nuclides);
    sp_response_init(response);
}

void sp_module_free(sp_module_t *module)
{
    if (!module) return;
    if (module->destroy) module->destroy(module);
    sp_free(module->state);
    sp_free(module);
}

/* ---------------- src/sp_calibration.c ---------------- */

/* 刻度模块：ADD 逐个核素谱缓存峰拟合样点，FINALIZE 统一计算刻度与响应矩阵。 */


typedef struct sp_cal_point {
    double E_nominal_keV;
    double E_fit_keV;
    double s_E_keV;
    double area;
    double s_area;
    double a;
    double s_a;
    double nu;
    double m;
    double shift_keV;
    double fwhm_keV;
    double s_fwhm_keV;
    double chi2_red;
    double activity;
    double intensity;
    double eps_hat;
    double s_eps_hat;
} sp_cal_point_t;

typedef struct sp_cal_state {
    sp_context_t *ctx;
    sp_cal_point_t *points;
    int n_points;
    int capacity;
    int n_spectra;
    int finalized;
    sp_cal_fit_point_t last_fit[SP_MAX_CAL_FIT_POINTS];
    int n_last_fit;
} sp_cal_state_t;

typedef struct fit_data {
    int nr;
    int nlines;
    const double *x;
    const double *y;
    const double *elines;
    double xc;
    double nu;
    double m;
    double asym_eps;
    double mismatch;
    double *shape;   /* nr*nlines，可写工作区 */
    double *cont;    /* nr*nlines */
} fit_data_t;

static double median10(const double *y, int nr)
{
    double v[10];
    int n = 0;
    for (int i = 0; i < 5 && i < nr; ++i) v[n++] = y[i];
    for (int i = nr - 5; i < nr; ++i) if (i >= 0) v[n++] = y[i];
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j)
            if (v[j] < v[i]) { double t = v[i]; v[i] = v[j]; v[j] = t; }
    return n ? v[n / 2] : 0.0;
}

static void fit_resid(const double *q, int nq, const void *data,
                      double *resid, int nr)
{
    fit_data_t *d = (fit_data_t *)data;
    int n = d->nlines;
    double a = q[2 * n];
    double shift = q[2 * n + 1];
    double c0 = q[2 * n + 2], c1 = q[2 * n + 3], c2 = q[2 * n + 4];
    (void)nq;
    if (a <= 0.0 || d->m <= 1.5) {
        for (int i = 0; i < nr; ++i) resid[i] = 1e6;
        return;
    }
    for (int k = 0; k < n; ++k) {
        double s = 0.0;
        double mu = d->elines[k] + shift;
        for (int i = 0; i < nr; ++i) {
            double v = sp_pearson4_shape(d->x[i], mu, a, d->nu, d->m,
                                         d->asym_eps);
            d->shape[i * n + k] = v;
            s += v;
        }
        if (s <= 0.0) s = 1.0;
        for (int i = 0; i < nr; ++i) d->shape[i * n + k] /= s;
    }
    for (int i = 0; i < nr; ++i) {
        double u = (d->x[i] - d->xc) / 100.0;
        double model = c0 + c1 * u + c2 * u * u;
        for (int k = 0; k < n; ++k)
            model += q[k] * d->shape[i * n + k]
                   + q[n + k] * d->cont[i * n + k];
        double yy = d->y[i];
        double sigma = sqrt(fmax(yy, 1.0)
                            + pow(d->mismatch * fmax(yy, 0.0), 2.0));
        resid[i] = (model - yy) / sigma;
    }
}

static void build_cont(fit_data_t *d)
{
    for (int k = 0; k < d->nlines; ++k) {
        double eg = d->elines[k];
        double edge = eg / (1.0 + 2.0 * eg / 511.0);
        double ew = fmax(0.08 * edge, 3.0);
        for (int i = 0; i < d->nr; ++i) {
            double x = d->x[i];
            double ramp = 0.35 + 0.65 * fmin(x / fmax(edge, 1.0), 1.0);
            double taper = 0.5 * (1.0 - tanh((x - edge) / ew));
            d->cont[i * d->nlines + k] =
                fmax(ramp * taper / fmax(edge, 1.0), 0.0);
        }
    }
}

static sp_status_t cal_append(sp_cal_state_t *s, const sp_cal_point_t *p)
{
    if (s->n_points >= s->capacity) {
        int cap = s->capacity ? s->capacity * 2 : 8;
        sp_cal_point_t *tmp = (sp_cal_point_t *)
            realloc(s->points, (size_t)cap * sizeof(sp_cal_point_t));
        if (!tmp) return SP_ERR_NO_MEMORY;
        s->points = tmp;
        s->capacity = cap;
    }
    s->points[s->n_points++] = *p;
    return SP_OK;
}

static int find_lib_entry(const char *name)
{
    if (!name) return -1;
    for (int i = 0; i < sp_lib_entries_count; ++i)
        if (strcmp(sp_lib_entries[i].name, name) == 0) return i;
    return -1;
}

static double nearest_intensity(double E)
{
    double best = 1.0, dist = 1e30;
    for (int i = 0; i < sp_lib_entries_count; ++i) {
        const sp_lib_entry_t *e = &sp_lib_entries[i];
        for (int k = 0; k < e->n_lines; ++k) {
            double d = fabs(e->lines[2 * k] - E);
            if (d < dist) { dist = d; best = e->lines[2 * k + 1]; }
        }
    }
    return dist < 2.0 ? best : 1.0;
}

static sp_status_t fit_group(sp_context_t *ctx, const double *axis,
                             const double *y, const double *elines,
                             const double *intens, int nlines,
                             double activity, sp_cal_state_t *state)
{
    const sp_config_t *c = &ctx->cfg;
    int N = c->n_channels;
    double mean_e = 0.0;
    for (int k = 0; k < nlines; ++k) mean_e += elines[k];
    mean_e /= nlines;
    double fw = sp_fwhm(ctx, mean_e);
    double lo = elines[0] - c->window_fwhm_low * fw;
    double hi = elines[nlines - 1] + c->window_fwhm_high * fw;
    int i0 = (int)((lo - c->min_keV) / c->bin_keV - 0.5);
    int i1 = (int)((hi - c->min_keV) / c->bin_keV - 0.5) + 1;
    if (i0 < 0) i0 = 0;
    if (i1 > N) i1 = N;
    int nr = i1 - i0;
    if (nr < 12) return SP_OK;

    double *x = (double *)sp_malloc((size_t)nr * sizeof(double));
    double *yy = (double *)sp_malloc((size_t)nr * sizeof(double));
    double *shape = (double *)sp_calloc((size_t)nr * nlines, sizeof(double));
    double *cont = (double *)sp_calloc((size_t)nr * nlines, sizeof(double));
    double *q = (double *)sp_calloc((size_t)(2 * nlines + 5), sizeof(double));
    double *lb = (double *)sp_malloc((size_t)(2 * nlines + 5) * sizeof(double));
    double *ub = (double *)sp_malloc((size_t)(2 * nlines + 5) * sizeof(double));
    double *cov = (double *)sp_calloc((size_t)(2 * nlines + 5), sizeof(double));
    if (!x || !yy || !shape || !cont || !q || !lb || !ub || !cov) {
        sp_free(x); sp_free(yy); sp_free(shape); sp_free(cont);
        sp_free(q); sp_free(lb); sp_free(ub); sp_free(cov);
        return SP_ERR_NO_MEMORY;
    }
    for (int i = 0; i < nr; ++i) {
        x[i] = axis[i0 + i];
        yy[i] = y[i0 + i];
    }
    fit_data_t d;
    d.nr = nr; d.nlines = nlines; d.x = x; d.y = yy; d.elines = elines;
    d.xc = mean_e; d.nu = 0.0; d.m = c->symmetric_m; d.asym_eps = 0.0;
    d.mismatch = c->model_mismatch_fraction;
    d.shape = shape; d.cont = cont;
    build_cont(&d);

    int nq = 2 * nlines + 5;
    double b0 = median10(yy, nr);
    double excess = 0.0;
    for (int i = 0; i < nr; ++i) excess += fmax(yy[i] - b0, 0.0);
    double area0 = fmax(excess / nlines, 10.0);
    for (int k = 0; k < nlines; ++k) {
        q[k] = area0; lb[k] = 0.0; ub[k] = 1e14;
        q[nlines + k] = 0.0; lb[nlines + k] = 0.0; ub[nlines + k] = 1e14;
    }
    q[2 * nlines] = fw / sp_width_factor(0.0, c->symmetric_m, 0.0);
    lb[2 * nlines] = 0.5; ub[2 * nlines] = 12.0 * fw;
    q[2 * nlines + 1] = 0.0;
    lb[2 * nlines + 1] = -8.0; ub[2 * nlines + 1] = 8.0;
    q[2 * nlines + 2] = fmax(b0, 0.0);
    lb[2 * nlines + 2] = 0.0; ub[2 * nlines + 2] = 1e8;
    q[2 * nlines + 3] = 0.0;
    lb[2 * nlines + 3] = -1e4; ub[2 * nlines + 3] = 1e4;
    q[2 * nlines + 4] = 0.0;
    lb[2 * nlines + 4] = -1e4; ub[2 * nlines + 4] = 1e4;

    double chi2 = 0.0;
    sp_status_t st = sp_lm_fit(fit_resid, &d, q, nq, lb, ub, nr, 600,
                               &chi2, cov);
    if (st != SP_OK) {
        sp_free(x); sp_free(yy); sp_free(shape); sp_free(cont);
        sp_free(q); sp_free(lb); sp_free(ub); sp_free(cov);
        return st;
    }
    double wfac = sp_width_factor(0.0, c->symmetric_m, 0.0);
    for (int k = 0; k < nlines; ++k) {
        sp_cal_point_t p;
        memset(&p, 0, sizeof(p));
        p.E_nominal_keV = elines[k];
        p.E_fit_keV = elines[k] + q[2 * nlines + 1];
        p.s_E_keV = sqrt(fmax(cov[2 * nlines + 1], 0.0));
        p.area = q[k];
        p.s_area = sqrt(fmax(cov[k], 0.0));
        p.a = q[2 * nlines];
        p.s_a = sqrt(fmax(cov[2 * nlines], 0.0));
        p.nu = 0.0;
        p.m = c->symmetric_m;
        p.shift_keV = q[2 * nlines + 1];
        p.fwhm_keV = p.a * wfac;
        p.s_fwhm_keV = wfac * p.s_a;
        p.chi2_red = chi2;
        p.activity = activity;
        p.intensity = intens[k];
        if (activity > 0.0 && intens[k] > 0.0) {
            p.eps_hat = p.area / (activity * intens[k]);
            p.s_eps_hat = p.s_area / (activity * intens[k]);
        }
        if (chi2 > c->chi2_max) continue;
        st = cal_append(state, &p);
        if (st != SP_OK) break;
    }
    sp_free(x); sp_free(yy); sp_free(shape); sp_free(cont);
    sp_free(q); sp_free(lb); sp_free(ub); sp_free(cov);
    return st;
}

static sp_status_t cal_add(sp_cal_state_t *s, const sp_spectrum_t *spec,
                           const sp_cal_info_t *info, sp_response_t *r)
{
    if (!spec || !info)
        return sp_response_error(r, SP_ERR_INVALID_ARG, "ADD 需要谱与核素信息");
    sp_context_t *ctx = s->ctx;
    int N = ctx->cfg.n_channels;
    int before_points = s->n_points;
    s->n_last_fit = 0;
    double *y = (double *)sp_malloc((size_t)N * sizeof(double));
    if (!y) return sp_response_error(r, SP_ERR_NO_MEMORY, "谱缓冲区分配失败");
    sp_status_t st = sp_spectrum_to_axis(ctx, spec, y);
    if (st != SP_OK) { sp_free(y); return sp_response_error(r, st, "谱重采样失败"); }

    int nlines = 0;
    const double *elines = NULL, *intens = NULL;
    double *own_e = NULL, *own_i = NULL;
    /* 显式线表优先：调用方可指定本次刻度只用核素的某条特征线，
       例如 Co57 只用 122.06 keV，跳过 136.47 keV 弱峰。 */
    if (info->lines_keV && info->n_lines > 0) {
        nlines = info->n_lines;
        elines = info->lines_keV;
        if (info->intensity) {
            intens = info->intensity;
        } else {
            own_i = (double *)sp_malloc((size_t)nlines * sizeof(double));
            if (!own_i) {
                sp_free(y);
                return sp_response_error(r, SP_ERR_NO_MEMORY, "强度缓冲区分配失败");
            }
            for (int k = 0; k < nlines; ++k)
                own_i[k] = nearest_intensity(info->lines_keV[k]);
            intens = own_i;
        }
    } else {
        int lib = info->nuclide ? find_lib_entry(info->nuclide) : -1;
        if (lib < 0) {
            sp_free(y);
            return sp_response_error(r, SP_ERR_INVALID_ARG,
                                     "需要核素名或显式能量线表");
        }
        const sp_lib_entry_t *e = &sp_lib_entries[lib];
        nlines = e->n_lines;
        own_e = (double *)sp_malloc((size_t)nlines * sizeof(double));
        own_i = (double *)sp_malloc((size_t)nlines * sizeof(double));
        if (!own_e || !own_i) {
            sp_free(own_e); sp_free(own_i); sp_free(y);
            return sp_response_error(r, SP_ERR_NO_MEMORY, "线表缓冲区分配失败");
        }
        for (int k = 0; k < nlines; ++k) {
            own_e[k] = e->lines[2 * k];
            own_i[k] = e->lines[2 * k + 1];
        }
        elines = own_e; intens = own_i;
    }

    /* 按 5 倍半高宽分组，组内多线共享 a 与 shift。 */
    int start = 0;
    while (start < nlines) {
        int end = start + 1;
        while (end < nlines) {
            double mean_e = 0.0;
            for (int k = start; k <= end; ++k) mean_e += elines[k];
            mean_e /= (end - start + 1);
            if (elines[end] - elines[end - 1] >=
                5.0 * sp_fwhm(ctx, mean_e)) break;
            ++end;
        }
        st = fit_group(ctx, ctx->axis_keV, y, elines + start, intens + start,
                       end - start, info->activity, s);
        if (st != SP_OK) break;
        start = end;
    }
    sp_free(own_e); sp_free(own_i); sp_free(y);
    if (st != SP_OK) return sp_response_error(r, st, "峰拟合失败");
    ++s->n_spectra;
    for (int k = before_points; k < s->n_points &&
         s->n_last_fit < SP_MAX_CAL_FIT_POINTS; ++k) {
        const sp_cal_point_t *p = &s->points[k];
        sp_cal_fit_point_t *q = &s->last_fit[s->n_last_fit++];
        q->E_nominal_keV = p->E_nominal_keV;
        q->E_fit_keV = p->E_fit_keV;
        q->area = p->area;
        q->a = p->a;
        q->nu = p->nu;
        q->m = p->m;
        q->shift_keV = p->shift_keV;
        q->fwhm_keV = p->fwhm_keV;
        q->chi2_red = p->chi2_red;
    }
    r->status = SP_OK;
    r->message = "刻度谱已缓存";
    return SP_OK;
}

static sp_status_t cal_build_matrix(sp_context_t *ctx,
                                    const sp_calibration_t *cal,
                                    sp_matrix_t **out)
{
    const sp_config_t *c = &ctx->cfg;
    int N = c->n_channels;
    int32_t *los = (int32_t *)sp_malloc((size_t)N * sizeof(int32_t));
    int32_t *his = (int32_t *)sp_malloc((size_t)N * sizeof(int32_t));
    if (!los || !his) { sp_free(los); sp_free(his); return SP_ERR_NO_MEMORY; }
    size_t nnz = 0;
    double bin = c->bin_keV;
    for (int j = 0; j < N; ++j) {
        double eg = ctx->axis_keV[j];
        double width = fmax(6.0 * sp_fwhm(ctx, eg), 12.0);
        int lo = (int)((eg - width - 0.5 * bin - c->min_keV) / bin);
        int hi = (int)((eg + width - 0.5 * bin - c->min_keV) / bin) + 1;
        if (lo < 0) lo = 0;
        if (hi > N) hi = N;
        if (hi <= lo) { los[j] = his[j] = lo; continue; }
        los[j] = lo; his[j] = hi;
        nnz += (size_t)(hi - lo);
    }
    sp_matrix_t *m = NULL;
    sp_status_t st = sp_matrix_create(&m, N, N, nnz);
    if (st != SP_OK) { sp_free(los); sp_free(his); return st; }
    size_t pos = 0;
    for (int j = 0; j < N; ++j) {
        m->col_ptr[j] = (int32_t)pos;
        int lo = los[j], hi = his[j];
        if (hi <= lo) continue;
        double eg = ctx->axis_keV[j];
        double a = sp_clip(sp_polyval(cal->shape_a, 3, eg), 0.8, 200.0);
        double nu = sp_clip(sp_polyval(cal->shape_nu, 1, eg), 0.0, 5.0);
        double mm = sp_clip(sp_polyval(cal->shape_m, 1, eg), 1.7, 40.0);
        double shift = sp_clip(sp_polyval(cal->shape_shift, 1, eg), -4.0, 4.0);
        double mu = eg + shift;
        int w = hi - lo;
        double *v = (double *)sp_malloc((size_t)w * sizeof(double));
        if (!v) { sp_matrix_free(m); sp_free(los); sp_free(his);
                  return SP_ERR_NO_MEMORY; }
        double s = 0.0;
        int fast = (fabs(nu) < 1e-12 && fabs(cal->asym_eps) < 1e-12);
        for (int i = 0; i < w; ++i) {
            double x = ctx->axis_keV[lo + i];
            double z;
            if (fast) {
                double xi = (x - mu) / a;
                z = exp(-mm * log1p(xi * xi));
            } else {
                z = sp_pearson4_shape(x, mu, a, nu, mm, cal->asym_eps);
            }
            v[i] = z;
            s += z;
        }
        if (s <= 0.0) s = 1.0;
        for (int i = 0; i < w; ++i) {
            m->row_idx[pos] = lo + i;
            m->val[pos] = (float)(v[i] / s);
            ++pos;
        }
        sp_free(v);
    }
    m->col_ptr[N] = (int32_t)pos;
    m->nnz = pos;
    st = sp_matrix_finalize_transpose(m);
    if (st != SP_OK) { sp_matrix_free(m); sp_free(los); sp_free(his); return st; }
    sp_free(los); sp_free(his);
    *out = m;
    return SP_OK;
}

static sp_status_t cal_finalize(sp_cal_state_t *s, sp_response_t *r)
{
    sp_context_t *ctx = s->ctx;
    const sp_config_t *c = &ctx->cfg;
    int n = s->n_points;
    if (n < 2)
        return sp_response_error(r, SP_ERR_NO_DATA, "有效刻度样点少于 2 个");
    double *xe = (double *)sp_malloc((size_t)n * sizeof(double));
    double *yf = (double *)sp_malloc((size_t)n * sizeof(double));
    double *yn = (double *)sp_malloc((size_t)n * sizeof(double));
    double *ym = (double *)sp_malloc((size_t)n * sizeof(double));
    double *ys = (double *)sp_malloc((size_t)n * sizeof(double));
    if (!xe || !yf || !yn || !ym || !ys) {
        sp_free(xe); sp_free(yf); sp_free(yn); sp_free(ym); sp_free(ys);
        return sp_response_error(r, SP_ERR_NO_MEMORY, "样点缓冲区分配失败");
    }
    for (int i = 0; i < n; ++i) {
        xe[i] = s->points[i].E_nominal_keV;
        yf[i] = s->points[i].E_fit_keV;
        yn[i] = s->points[i].nu;
        ym[i] = s->points[i].m;
        ys[i] = s->points[i].shift_keV;
    }
    sp_calibration_t *cal = (sp_calibration_t *)
        sp_calloc(1, sizeof(sp_calibration_t));
    if (!cal) {
        sp_free(xe); sp_free(yf); sp_free(yn); sp_free(ym); sp_free(ys);
        return sp_response_error(r, SP_ERR_NO_MEMORY, "刻度结果分配失败");
    }
    cal->n_channels = c->n_channels;
    cal->min_keV = c->min_keV;
    cal->bin_keV = c->bin_keV;
    cal->asym_eps = 0.0;
    cal->eff_ref_keV = 100.0;
    cal->n_points = n;

    sp_status_t st = sp_polyfit(xe, yf, n, 1, cal->energy_coef);
    if (st == SP_OK) st = sp_polyfit(xe, yn, n, 1, cal->shape_nu);
    if (st == SP_OK) st = sp_polyfit(xe, ym, n, 1, cal->shape_m);
    if (st == SP_OK) st = sp_polyfit(xe, ys, n, 1, cal->shape_shift);
    if (st != SP_OK) goto fail;

    double maxres = 0.0;
    for (int i = 0; i < n; ++i) {
        double d = fabs(yf[i] - sp_polyval(cal->energy_coef, 1, xe[i]));
        if (d > maxres) maxres = d;
    }
    cal->max_abs_residual_keV = maxres;

    /* 峰宽系数由解析模型给出能量依赖形状，再用实测峰宽与解析峰宽之比
       修正。log(FWHM_meas/FWHM_ana) 对 log(E) 拟合一次多项式，两组以上
       有效样点时曲线同时反映整体倍率和随能量的倾斜，实测样点因此落在
       曲线上；没有有效峰宽时保留原解析采样。 */
    double ratio_coef[2] = {0.0, 0.0};
    int nr = 0;
    double *rl = (double *)sp_malloc((size_t)(n + 1) * sizeof(double));
    double *rr = (double *)sp_malloc((size_t)(n + 1) * sizeof(double));
    if (rl && rr) {
        for (int i = 0; i < n; ++i) {
            const double fwhm = s->points[i].fwhm_keV;
            const double e = xe[i];
            if (!(fwhm > 0.0) || !(e > 0.0)) continue;
            const double ana = sp_fwhm(ctx, e);
            if (!(ana > 0.0)) continue;
            rl[nr] = log(e);
            rr[nr] = log(fwhm / ana);
            ++nr;
        }
        if (nr >= 2) {
            st = sp_polyfit(rl, rr, nr, 1, ratio_coef);
            if (st != SP_OK) nr = 0;
        } else if (nr == 1) {
            ratio_coef[0] = rr[0];
        }
    }
    sp_free(rl); sp_free(rr);

    int P = c->a_fit_points;
    double *ga = (double *)sp_malloc((size_t)P * sizeof(double));
    double *ya = (double *)sp_malloc((size_t)P * sizeof(double));
    if (!ga || !ya) {
        sp_free(ga); sp_free(ya); st = SP_ERR_NO_MEMORY; goto fail;
    }
    for (int i = 0; i < P; ++i) {
        double e = c->a_fit_range_keV[0]
                 + (c->a_fit_range_keV[1] - c->a_fit_range_keV[0])
                   * i / (P - 1);
        double nu = sp_clip(sp_polyval(cal->shape_nu, 1, e), 0.0, 5.0);
        double mm = sp_clip(sp_polyval(cal->shape_m, 1, e), 1.7, 40.0);
        const double corr = nr > 0
                            ? exp(sp_polyval(ratio_coef, 1, log(e))) : 1.0;
        ga[i] = e;
        ya[i] = sp_fwhm(ctx, e) * corr / sp_width_factor(nu, mm, 0.0);
    }
    st = sp_polyfit(ga, ya, P, 3, cal->shape_a);
    sp_free(ga); sp_free(ya);
    if (st != SP_OK) goto fail;

    /* 效率定标：模拟给出的预测曲线只差一个绝对幅度，能量依赖形状保持不变。
       每个已知源强的峰给出实测效率 eps_hat，与当前预测曲线在该能量的取值
       之比取对数，多个峰取几何平均，得到整条曲线共同的幅度修正 exp(logk)。
       这样单点 Co57 即可完成定标，多源时也不会改动预测曲线的形状。 */
    int ng = 0;
    double sum_logk = 0.0;
    for (int i = 0; i < n; ++i) {
        if (xe[i] <= 40.0 || s->points[i].eps_hat <= 0.0) continue;
        double eps_cur = exp(sp_polyval(ctx->eff_poly, 3,
                                        log(xe[i] / ctx->eff_ref_keV)));
        if (eps_cur <= 0.0) continue;
        sum_logk += log(s->points[i].eps_hat / eps_cur);
        ++ng;
    }
    if (ng >= 1) {
        double logk = sum_logk / ng;
        cal->eff_ref_keV = ctx->eff_ref_keV;
        for (int j = 0; j < 4; ++j) cal->eff_poly[j] = ctx->eff_poly[j];
        /* 多项式按 Horner 求值，末位是常数项；常数项加 logk 等于整条曲线乘 exp(logk)。 */
        cal->eff_poly[3] += logk;
        cal->eff_valid = 1;
        double maxdev = 0.0;
        for (int i = 0; i < n; ++i) {
            if (xe[i] <= 40.0 || s->points[i].eps_hat <= 0.0) continue;
            double pred = exp(sp_polyval(cal->eff_poly, 3,
                                         log(xe[i] / cal->eff_ref_keV)));
            double d = fabs(pred / s->points[i].eps_hat - 1.0);
            if (d > maxdev) maxdev = d;
        }
        cal->max_relative_deviation = maxdev;
    }

    st = cal_build_matrix(ctx, cal, &cal->response);
    if (st != SP_OK) goto fail;
    st = sp_context_adopt_calibration(ctx, cal);
    if (st != SP_OK) goto fail;

    r->calibration = ctx->cal;
    r->status = SP_OK;
    r->message = "刻度完成，响应矩阵已生成";
    s->finalized = 1;
    sp_free(xe); sp_free(yf); sp_free(yn); sp_free(ym); sp_free(ys);
    return SP_OK;

fail:
    sp_free(xe); sp_free(yf); sp_free(yn); sp_free(ym); sp_free(ys);
    sp_calibration_free(cal);
    return sp_response_error(r, st, sp_status_message(st));
}

/* 用内置参数构造默认刻度与响应矩阵。峰宽由三点分段 FWHM 模型给出，并按
   FINALIZE 的同一换算把 FWHM 拟合成 Pearson-IV 宽度参数 a 的三次多项式，
   因此默认矩阵与实测刻度矩阵采用完全相同的构造规则。能量刻度取恒等映射，
   eff_valid 置 0 使效率修正沿用 sp_context_load_dir 已载入的曲线。 */
sp_status_t sp_context_load_default_calibration(sp_context_t *ctx)
{
    if (!ctx) return SP_ERR_INVALID_ARG;
    const sp_config_t *c = &ctx->cfg;

    sp_calibration_t *cal = (sp_calibration_t *)
        sp_calloc(1, sizeof(sp_calibration_t));
    if (!cal) return SP_ERR_NO_MEMORY;

    cal->n_channels = c->n_channels;
    cal->min_keV = c->min_keV;
    cal->bin_keV = c->bin_keV;
    cal->energy_coef[0] = 1.0;
    cal->energy_coef[1] = 0.0;
    cal->shape_nu[0] = 0.0;
    cal->shape_nu[1] = 0.0;
    cal->shape_m[0] = c->symmetric_m;
    cal->shape_m[1] = 0.0;
    cal->shape_shift[0] = 0.0;
    cal->shape_shift[1] = 0.0;
    cal->asym_eps = 0.0;
    cal->eff_ref_keV = 100.0;
    cal->eff_valid = 0;
    cal->n_points = 0;          /* 0 表示内置默认，而非实测刻度样点 */

    int P = c->a_fit_points;
    double *ga = (double *)sp_malloc((size_t)P * sizeof(double));
    double *ya = (double *)sp_malloc((size_t)P * sizeof(double));
    if (!ga || !ya) {
        sp_free(ga); sp_free(ya);
        sp_calibration_free(cal);
        return SP_ERR_NO_MEMORY;
    }
    for (int i = 0; i < P; ++i) {
        double e = c->a_fit_range_keV[0]
                 + (c->a_fit_range_keV[1] - c->a_fit_range_keV[0])
                   * i / (P - 1);
        ga[i] = e;
        ya[i] = sp_fwhm(ctx, e) / ctx->width_factor_symmetric;
    }
    sp_status_t st = sp_polyfit(ga, ya, P, 3, cal->shape_a);
    sp_free(ga);
    sp_free(ya);
    if (st != SP_OK) { sp_calibration_free(cal); return st; }

    st = cal_build_matrix(ctx, cal, &cal->response);
    if (st != SP_OK) { sp_calibration_free(cal); return st; }
    st = sp_context_adopt_calibration(ctx, cal);
    if (st != SP_OK) { sp_calibration_free(cal); return st; }
    return SP_OK;
}

static sp_status_t cal_process(sp_module_t *module, const sp_request_t *req,
                               sp_response_t *r)
{
    sp_cal_state_t *s = (sp_cal_state_t *)module->state;
    if (!s) return sp_response_error(r, SP_ERR_BAD_STATE, "刻度模块状态为空");
    switch (req->op) {
    case SP_OP_ADD:
        if (s->finalized) {
            s->finalized = 0;
            sp_calibration_free(s->ctx->cal);
            s->ctx->cal = NULL;
            s->ctx->eff_loaded = 0;
        }
        return cal_add(s, req->spectrum, req->info, r);
    case SP_OP_FINALIZE:
        return cal_finalize(s, r);
    case SP_OP_RESET:
        s->n_points = 0;
        s->n_spectra = 0;
        s->n_last_fit = 0;
        s->finalized = 0;
        sp_calibration_free(s->ctx->cal);
        s->ctx->cal = NULL;
        s->ctx->eff_loaded = 0;
        r->status = SP_OK;
        r->message = "刻度状态已清空";
        return SP_OK;
    default:
        return sp_response_error(r, SP_ERR_UNSUPPORTED,
                                 "刻度模块只支持 ADD、FINALIZE、RESET");
    }
}

int sp_calibration_last_fit(const sp_module_t *module,
                            sp_cal_fit_point_t *out, int n_max)
{    if (!module || module->kind != SP_MODULE_CALIBRATION ||
        !module->state || !out || n_max <= 0) return 0;
    const sp_cal_state_t *s = (const sp_cal_state_t *)module->state;
    int n = s->n_last_fit;
    if (n > n_max) n = n_max;
    if (n > SP_MAX_CAL_FIT_POINTS) n = SP_MAX_CAL_FIT_POINTS;
    if (n > 0)
        memcpy(out, s->last_fit, (size_t)n * sizeof(sp_cal_fit_point_t));
    return n;
}

sp_status_t sp_calibration_add_fit_points(sp_module_t *module,
                                          const sp_cal_fit_point_t *points,
                                          int n_points)
{
    if (!module || module->kind != SP_MODULE_CALIBRATION || !module->state ||
        !points || n_points <= 0)
        return SP_ERR_INVALID_ARG;
    sp_cal_state_t *s = (sp_cal_state_t *)module->state;
    if (s->finalized) {
        s->finalized = 0;
        sp_calibration_free(s->ctx->cal);
        s->ctx->cal = NULL;
        s->ctx->eff_loaded = 0;
    }
    for (int k = 0; k < n_points; ++k) {
        sp_cal_point_t p;
        memset(&p, 0, sizeof(p));
        p.E_nominal_keV = points[k].E_nominal_keV;
        p.E_fit_keV = points[k].E_fit_keV;
        p.area = points[k].area;
        p.a = points[k].a;
        p.nu = points[k].nu;
        p.m = points[k].m;
        p.shift_keV = points[k].shift_keV;
        p.fwhm_keV = points[k].fwhm_keV;
        p.chi2_red = points[k].chi2_red;
        p.activity = points[k].activity;
        p.intensity = points[k].intensity;
        /* 由已知源强反推全能峰效率。峰位与标称能量的偏差用识别同一套
           峰形权重修正，使单点定标后的效率与识别活度口径严格一致。 */
        if (p.activity > 0.0 && p.intensity > 0.0) {
            double shape = sp_fwhm(s->ctx, p.E_nominal_keV) / 2.355;
            if (shape < 0.3) shape = 0.3;
            double d = (p.E_fit_keV - p.E_nominal_keV) / shape;
            double w = exp(-0.5 * d * d);
            p.eps_hat = p.area / (p.activity * p.intensity * w);
            p.s_eps_hat = 0.0;
        }
        const sp_status_t st = cal_append(s, &p);
        if (st != SP_OK) return st;
        if (s->n_last_fit < SP_MAX_CAL_FIT_POINTS)
            s->last_fit[s->n_last_fit++] = points[k];
    }
    ++s->n_spectra;
    return SP_OK;
}

static void cal_destroy(sp_module_t *module)
{
    sp_cal_state_t *s = (sp_cal_state_t *)module->state;
    if (!s) return;
    sp_free(s->points);
    s->points = NULL;
}

sp_status_t sp_create_calibration(sp_context_t *ctx, sp_module_t **out)
{
    if (!ctx || !out) return SP_ERR_INVALID_ARG;
    sp_module_t *m = (sp_module_t *)sp_calloc(1, sizeof(sp_module_t));
    sp_cal_state_t *s = (sp_cal_state_t *)sp_calloc(1, sizeof(sp_cal_state_t));
    if (!m || !s) { sp_free(m); sp_free(s); return SP_ERR_NO_MEMORY; }
    s->ctx = ctx;
    m->name = "calibration";
    m->kind = SP_MODULE_CALIBRATION;
    m->process = cal_process;
    m->destroy = cal_destroy;
    m->state = s;
    m->context = ctx;
    *out = m;
    return SP_OK;
}

/* ---------------- src/sp_deconvolve.c ---------------- */

/* sp_deconvolve.c
 *
 * 反卷积模块。先用 Shepp-Vardi MLEM 迭代求解释卷积谱 phi，再在局部窗口内
 * 用响应矩阵列做加权最小二乘，给出峰位、峰面积与不确定度。算法口径与
 * specpipe/deconvolve.py 一致：平滑宽度、峰间距、窗口都以道或 keV 为单位。
 */

/* deconvolve.py 中写死的数值口径 */
#define DEC_INIT_SIGMA   2.0    /* phi 初值的高斯平滑宽度 */
#define DEC_INIT_FLOOR   1e-6   /* phi 初值下限 */
#define DEC_TINY         1e-9   /* 灵敏度、预测值、偏差里用到的下限 */
#define DEC_TRACK_STEP   10     /* 每 10 轮记录一次泊松偏差 */
#define DEC_DEN_EPS      1e-12  /* 抛物线插值分母的判定阈值 */
#define DEC_PEAK_DIST    4      /* 取峰的最小道间距 */
#define DEC_GROUP_FWHM   5.0    /* 分组间距 = 5*fwhm */
#define DEC_MIN_PTS      12     /* 拟合窗口最少点数 */
#define DEC_BG_SCALE     100.0  /* 线性本底列的能量归一化 */
#define DEC_SE_BASE      0.30   /* sE = 0.30 + 0.0002*E */
#define DEC_SE_SLOPE     0.0002

/* 能量轴：优先用上下文里预计算好的轴，没有时按道中心公式现算 */
static double dec_axis(const sp_context_t *ctx, int i)
{
    if (ctx->axis_keV)
        return ctx->axis_keV[i];
    return ctx->cfg.min_keV + ((double)i + 0.5) * ctx->cfg.bin_keV;
}

/* 把响应矩阵第 j 列展开成按行号索引的稠密数组 */
static void dec_column(const sp_matrix_t *S, int j, double *col)
{
    memset(col, 0, (size_t)S->rows * sizeof(double));
    for (int32_t p = S->col_ptr[j]; p < S->col_ptr[j + 1]; ++p)
        col[S->row_idx[p]] = (double)S->val[p];
}

typedef struct {
    int idx;
    double h;
} dec_cand_t;

static int dec_cmp_cand(const void *a, const void *b)
{
    double x = ((const dec_cand_t *)a)->h;
    double y = ((const dec_cand_t *)b)->h;
    return (x > y) ? -1 : ((x < y) ? 1 : 0);   /* 峰高降序 */
}

static int dec_cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static int dec_cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static int dec_cmp_peak(const void *a, const void *b)
{
    double x = ((const sp_peak_t *)a)->E_keV;
    double y = ((const sp_peak_t *)b)->E_keV;
    return (x > y) - (x < y);
}

/* 峰表提取：寻峰、分组、局部加权拟合，结果写进调用者给的 out 结构 */
sp_status_t sp_extract_peaks(sp_context_t *ctx, const double *mu,
                             const double *phi, sp_peak_list_t *out)
{
    sp_status_t rc = SP_OK;
    dec_cand_t *cand = NULL;
    int *keep = NULL, *gs = NULL, *ge = NULL, *sel = NULL;
    double *energies = NULL, *colbuf = NULL, *A = NULL;
    double *G = NULL, *rhs = NULL, *Gs = NULL, *rs = NULL;
    double *coef = NULL, *cov = NULL, *w2 = NULL, *yarr = NULL;
    double *area = NULL, *sA = NULL;
    sp_peak_t *items = NULL;
    int n = 0, nc = 0, nk = 0, m = 0, ng = 0;
    const sp_calibration_t *cal;
    const sp_matrix_t *S;
    double peak_max, prom, bin;

    if (!out)
        return SP_ERR_INVALID_ARG;
    out->n = 0;
    out->items = NULL;
    if (!ctx || !mu || !phi)
        return SP_ERR_INVALID_ARG;

    cal = sp_context_calibration(ctx);
    if (!cal || !cal->response)
        return SP_ERR_BAD_STATE;
    S = cal->response;
    n = ctx->cfg.n_channels;
    if (n <= 0 || S->rows != n || S->cols != n)
        return SP_ERR_BAD_STATE;
    bin = ctx->cfg.bin_keV;

    /* 1. 峰高阈值。低能截止以下的电子学噪声峰不计入全局峰高，也不参与
       局部极大搜索，否则 pedestal 会把阈值抬到真实全能峰之上。 */
    int i_min = 0;
    while (i_min < n && dec_axis(ctx, i_min) < ctx->cfg.min_energy_keV)
        ++i_min;
    peak_max = 0.0;
    for (int i = i_min; i < n; ++i)
        if (phi[i] > peak_max)
            peak_max = phi[i];
    prom = fmax(ctx->cfg.prominence_fraction * peak_max,
                ctx->cfg.prominence_poisson_k * sqrt(peak_max));

    /* 2. 局部极大 + prominence 过滤 */
    cand = (dec_cand_t *)sp_malloc((size_t)n * sizeof(dec_cand_t));
    if (!cand) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
    for (int i = (i_min > 1 ? i_min : 1); i < n - 1; ++i) {
        double lmin, rmin, pv;
        if (!(phi[i] > phi[i - 1] && phi[i] > phi[i + 1]))
            continue;
        /* 向两侧扩展到遇到更高的峰为止，取两侧较低的基座高度 */
        lmin = phi[i];
        for (int j = i - 1; j >= i_min && phi[j] <= phi[i]; --j)
            if (phi[j] < lmin) lmin = phi[j];
        rmin = phi[i];
        for (int j = i + 1; j < n && phi[j] <= phi[i]; ++j)
            if (phi[j] < rmin) rmin = phi[j];
        pv = phi[i] - fmax(lmin, rmin);
        if (pv >= prom) {
            cand[nc].idx = i;
            cand[nc].h = phi[i];
            ++nc;
        }
    }

    /* 3. distance：按峰高降序贪心保留，间距小于 4 道的舍去 */
    keep = (int *)sp_malloc((size_t)(nc > 0 ? nc : 1) * sizeof(int));
    if (!keep) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
    if (nc > 1)
        qsort(cand, (size_t)nc, sizeof(dec_cand_t), dec_cmp_cand);
    for (int c = 0; c < nc; ++c) {
        int idx = cand[c].idx, ok = 1;
        for (int k = 0; k < nk; ++k)
            if (abs(idx - keep[k]) < DEC_PEAK_DIST) { ok = 0; break; }
        if (ok)
            keep[nk++] = idx;
    }
    if (nk > 1)
        qsort(keep, (size_t)nk, sizeof(int), dec_cmp_int);

    /* 4. 抛物线插值细化峰位 */
    energies = (double *)sp_malloc((size_t)(nk > 0 ? nk : 1) * sizeof(double));
    if (!energies) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
    for (int k = 0; k < nk; ++k) {
        int i = keep[k];
        double y0, y1, y2, den, dv, e0;
        if (i == 0 || i >= n - 1)
            continue;
        y0 = phi[i - 1]; y1 = phi[i]; y2 = phi[i + 1];
        den = y0 - 2.0 * y1 + y2;
        dv = fabs(den) > DEC_DEN_EPS ? 0.5 * (y0 - y2) / den : 0.0;
        dv = sp_clip(dv, -1.0, 1.0);
        e0 = dec_axis(ctx, i) + dv * bin;
        if (e0 >= ctx->cfg.min_energy_keV)
            energies[m++] = e0;
    }
    if (m == 0)
        goto cleanup;
    if (m > 1)
        qsort(energies, (size_t)m, sizeof(double), dec_cmp_double);

    area = (double *)sp_calloc((size_t)m, sizeof(double));
    sA = (double *)sp_calloc((size_t)m, sizeof(double));
    if (!area || !sA) { rc = SP_ERR_NO_MEMORY; goto cleanup; }

    /* 5. 按 5*fwhm 分组，energies 已升序，故每组是连续一段 */
    gs = (int *)sp_malloc((size_t)m * sizeof(int));
    ge = (int *)sp_malloc((size_t)m * sizeof(int));
    if (!gs || !ge) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
    for (int k = 0; k < m; ++k) {
        double e = energies[k];
        double fw = sp_fwhm(ctx, e);
        if (ng > 0 && (e - energies[ge[ng - 1]]) < DEC_GROUP_FWHM * fw)
            ge[ng - 1] = k;
        else {
            gs[ng] = k; ge[ng] = k; ++ng;
        }
    }

    /* 6. 逐组做局部加权最小二乘 */
    for (int g = 0; g < ng; ++g) {
        int a = gs[g], b = ge[g];
        int mgrp = b - a + 1, ncol = mgrp + 2, ns = 0;
        double gmean = 0.0, fw, lo, hi;

        for (int k = a; k <= b; ++k)
            gmean += energies[k];
        gmean /= (double)mgrp;
        fw = sp_fwhm(ctx, gmean);
        lo = energies[a] - ctx->cfg.area_window_fwhm * fw;
        hi = energies[b] + ctx->cfg.area_window_fwhm * fw;

        /* 窗口内的道址 */
        sp_free(sel);
        sel = (int *)sp_malloc((size_t)n * sizeof(int));
        if (!sel) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
        for (int i = 0; i < n; ++i) {
            double e = dec_axis(ctx, i);
            if (e >= lo && e <= hi)
                sel[ns++] = i;
        }
        if (ns < DEC_MIN_PTS)
            continue;

        /* 设计矩阵 A：各峰响应列、常数列、线性本底列 */
        sp_free(A);
        A = (double *)sp_calloc((size_t)ns * (size_t)ncol, sizeof(double));
        sp_free(colbuf);
        colbuf = (double *)sp_calloc((size_t)n, sizeof(double));
        if (!A || !colbuf) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
        for (int k = 0; k < mgrp; ++k) {
            double jd = (energies[a + k] - 0.5 * bin) / bin;
            int j = (int)round(jd);
            if (j < 0) j = 0;
            else if (j > n - 1) j = n - 1;
            dec_column(S, j, colbuf);
            for (int ii = 0; ii < ns; ++ii)
                A[(size_t)ii * ncol + k] = colbuf[sel[ii]];
        }
        for (int ii = 0; ii < ns; ++ii) {
            A[(size_t)ii * ncol + mgrp] = 1.0;
            A[(size_t)ii * ncol + mgrp + 1] =
                (dec_axis(ctx, sel[ii]) - gmean) / DEC_BG_SCALE;
        }

        /* 权 w=1/sqrt(max(y,1))，这里用 w^2=1/max(y,1) 构造正规方程 */
        sp_free(w2);
        w2 = (double *)sp_malloc((size_t)ns * sizeof(double));
        sp_free(yarr);
        yarr = (double *)sp_malloc((size_t)ns * sizeof(double));
        if (!w2 || !yarr) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
        for (int ii = 0; ii < ns; ++ii) {
            yarr[ii] = mu[sel[ii]];
            w2[ii] = 1.0 / fmax(yarr[ii], 1.0);
        }

        /* G = A^T W A，rhs = A^T W y */
        sp_free(G);
        G = (double *)sp_calloc((size_t)ncol * (size_t)ncol, sizeof(double));
        sp_free(rhs);
        rhs = (double *)sp_calloc((size_t)ncol, sizeof(double));
        if (!G || !rhs) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
        for (int k = 0; k < ncol; ++k) {
            for (int l = 0; l < ncol; ++l) {
                double s = 0.0;
                for (int ii = 0; ii < ns; ++ii)
                    s += w2[ii] * A[(size_t)ii * ncol + k] *
                         A[(size_t)ii * ncol + l];
                G[(size_t)k * ncol + l] = s;
            }
            double sr = 0.0;
            for (int ii = 0; ii < ns; ++ii)
                sr += w2[ii] * A[(size_t)ii * ncol + k] * yarr[ii];
            rhs[k] = sr;
        }

        /* 协方差取 G 的逆，系数另用一份副本解线性方程 */
        sp_free(cov);
        cov = (double *)sp_malloc((size_t)ncol * (size_t)ncol * sizeof(double));
        sp_free(coef);
        coef = (double *)sp_malloc((size_t)ncol * sizeof(double));
        sp_free(Gs);
        Gs = (double *)sp_malloc((size_t)ncol * (size_t)ncol * sizeof(double));
        sp_free(rs);
        rs = (double *)sp_malloc((size_t)ncol * sizeof(double));
        if (!cov || !coef || !Gs || !rs) {
            rc = SP_ERR_NO_MEMORY; goto cleanup;
        }
        if (sp_matrix_inverse(G, ncol, cov) != SP_OK)
            continue;
        memcpy(Gs, G, (size_t)ncol * (size_t)ncol * sizeof(double));
        memcpy(rs, rhs, (size_t)ncol * sizeof(double));
        if (sp_linear_solve(Gs, rs, ncol, coef) != SP_OK)
            continue;

        for (int k = 0; k < mgrp; ++k) {
            double c = cov[(size_t)k * ncol + k];
            area[a + k] = coef[k];
            sA[a + k] = sqrt(c > 0.0 ? c : 0.0);
        }
    }

    /* 7. 生成峰表行并过滤显著性不足的峰 */
    items = (sp_peak_t *)sp_calloc((size_t)m, sizeof(sp_peak_t));
    if (!items) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
    {
        int count = 0;
        double sys = ctx->cfg.area_systematic_fraction;
        for (int k = 0; k < m; ++k) {
            double e0 = energies[k], a = area[k], sa = sA[k], sat;
            if (sa <= 0.0 || a / sa < ctx->cfg.min_sigma)
                continue;
            sat = sqrt(sa * sa + (sys * a) * (sys * a));
            items[count].E_keV = e0;
            items[count].sE_keV = DEC_SE_BASE + DEC_SE_SLOPE * e0;
            items[count].area = a;
            items[count].sA_stat = sa;
            items[count].sA_total = sat;
            items[count].sn = a / sa;
            ++count;
        }
        if (count > 1)
            qsort(items, (size_t)count, sizeof(sp_peak_t), dec_cmp_peak);
        if (count == 0) {
            sp_free(items);
            items = NULL;
        }
        out->n = count;
        out->items = items;
        items = NULL;   /* 所有权交给 out */
    }

cleanup:
    sp_free(cand); sp_free(keep); sp_free(gs); sp_free(ge); sp_free(sel);
    sp_free(energies); sp_free(colbuf); sp_free(A);
    sp_free(G); sp_free(rhs); sp_free(Gs); sp_free(rs);
    sp_free(coef); sp_free(cov); sp_free(w2); sp_free(yarr);
    sp_free(area); sp_free(sA); sp_free(items);
    if (rc != SP_OK) {
        out->n = 0;
        out->items = NULL;
    }
    return rc;
}

/* MLEM 求解 + 峰表提取，结果的所有权交给 out */
sp_status_t sp_deconvolve_run(sp_context_t *ctx, const double *mu,
                              sp_deconv_result_t *out)
{
    sp_status_t rc = SP_OK;
    double *phi = NULL, *tmp = NULL, *pred = NULL, *ratio = NULL;
    double *t = NULL, *sens = NULL;
    sp_peak_list_t *peaks = NULL;
    double dev = 0.0;
    int n, iters;
    const sp_calibration_t *cal;
    const sp_matrix_t *S;

    if (!out)
        return SP_ERR_INVALID_ARG;
    out->phi = NULL;
    out->peaks = NULL;
    out->deviance = 0.0;
    if (!ctx || !mu)
        return SP_ERR_INVALID_ARG;

    cal = sp_context_calibration(ctx);
    if (!cal || !cal->response)
        return SP_ERR_BAD_STATE;
    S = cal->response;
    n = ctx->cfg.n_channels;
    if (n <= 0 || S->rows != n || S->cols != n)
        return SP_ERR_BAD_STATE;

    phi = (double *)sp_malloc((size_t)n * sizeof(double));
    tmp = (double *)sp_malloc((size_t)n * sizeof(double));
    pred = (double *)sp_malloc((size_t)n * sizeof(double));
    ratio = (double *)sp_malloc((size_t)n * sizeof(double));
    t = (double *)sp_malloc((size_t)n * sizeof(double));
    sens = (double *)sp_malloc((size_t)n * sizeof(double));
    if (!phi || !tmp || !pred || !ratio || !t || !sens) {
        rc = SP_ERR_NO_MEMORY; goto cleanup;
    }

    /* 灵敏度：第 j 列元素和，取下限 */
    for (int j = 0; j < n; ++j) {
        double s = 0.0;
        for (int32_t p = S->col_ptr[j]; p < S->col_ptr[j + 1]; ++p)
            s += (double)S->val[p];
        sens[j] = s > DEC_TINY ? s : DEC_TINY;
    }

    /* phi 初值：mu 平滑后取下限 */
    sp_gauss_smooth(mu, n, DEC_INIT_SIGMA, tmp);
    for (int i = 0; i < n; ++i)
        phi[i] = tmp[i] > DEC_INIT_FLOOR ? tmp[i] : DEC_INIT_FLOOR;

    iters = ctx->cfg.iterations;
    for (int it = 0; it < iters; ++it) {
        double sig = ctx->cfg.smooth_sigma_channel;
        sp_matrix_mul(S, phi, pred);
        for (int i = 0; i < n; ++i)
            if (pred[i] < DEC_TINY) pred[i] = DEC_TINY;
        for (int i = 0; i < n; ++i)
            tmp[i] = mu[i] / pred[i];
        sp_gauss_smooth(tmp, n, sig, ratio);
        sp_matrix_tmul(S, ratio, t);
        for (int j = 0; j < n; ++j) {
            double v = phi[j] * t[j] / sens[j];
            phi[j] = v > 0.0 ? v : 0.0;
        }
        /* 每 10 轮及末轮记录泊松偏差，out 取最后一次 */
        if (it % DEC_TRACK_STEP == 0 || it == iters - 1) {
            double s = 0.0;
            for (int i = 0; i < n; ++i) {
                double q = pred[i] > DEC_TINY ? pred[i] : DEC_TINY;
                s += q - mu[i];
                if (mu[i] > 0.0)
                    s += mu[i] * log(fmax(mu[i], DEC_TINY) / q);
            }
            dev = 2.0 * s;
        }
    }

    peaks = (sp_peak_list_t *)sp_calloc(1, sizeof(sp_peak_list_t));
    if (!peaks) { rc = SP_ERR_NO_MEMORY; goto cleanup; }
    rc = sp_extract_peaks(ctx, mu, phi, peaks);
    if (rc != SP_OK)
        goto cleanup;

    out->phi = phi; phi = NULL;                 /* 所有权转移 */
    out->peaks = peaks; peaks = NULL;           /* 所有权转移 */
    out->deviance = dev;

cleanup:
    sp_free(phi); sp_free(tmp); sp_free(pred); sp_free(ratio);
    sp_free(t); sp_free(sens);
    if (peaks)
        sp_peak_list_free(peaks);
    return rc;
}

void sp_deconv_result_free(sp_deconv_result_t *r)
{
    if (!r)
        return;
    sp_free(r->phi);
    if (r->peaks)
        sp_peak_list_free(r->peaks);
    r->phi = NULL;
    r->peaks = NULL;
    r->deviance = 0.0;
}

/* ------------------------------ 模块封装 ------------------------------ */

typedef struct {
    double *cache_mu;   /* 最近一次输入谱，供 RESET 清空 */
} dec_state_t;

static void dec_clear_cache(dec_state_t *s)
{
    if (!s)
        return;
    sp_free(s->cache_mu);
    s->cache_mu = NULL;
}

static sp_status_t dec_process(sp_module_t *module,
                               const sp_request_t *request,
                               sp_response_t *response)
{
    dec_state_t *s;
    sp_context_t *ctx;
    sp_deconv_result_t result;
    sp_status_t rc;
    double *mu;
    int n;

    if (!module || !request || !response)
        return SP_ERR_INVALID_ARG;
    sp_response_init(response);
    s = (dec_state_t *)module->state;

    if (request->op == SP_OP_RESET) {
        dec_clear_cache(s);
        return SP_OK;
    }
    if (request->op != SP_OP_RUN)
        return sp_response_error(response, SP_ERR_UNSUPPORTED,
                                 "deconvolution: unsupported operation");
    if (!module->context || !request->spectrum)
        return sp_response_error(response, SP_ERR_INVALID_ARG,
                                 "deconvolution: missing context or spectrum");

    ctx = module->context;
    n = ctx->cfg.n_channels;
    if (n <= 0)
        return sp_response_error(response, SP_ERR_BAD_STATE,
                                 "deconvolution: invalid n_channels");

    mu = (double *)sp_malloc((size_t)n * sizeof(double));
    if (!mu)
        return sp_response_error(response, SP_ERR_NO_MEMORY,
                                 "deconvolution: out of memory");
    rc = sp_spectrum_to_axis(ctx, request->spectrum, mu);
    if (rc != SP_OK) {
        sp_free(mu);
        return sp_response_error(response, rc,
                                 "deconvolution: spectrum_to_axis failed");
    }

    rc = sp_deconvolve_run(ctx, mu, &result);
    if (rc != SP_OK) {
        sp_deconv_result_free(&result);
        sp_free(mu);
        return sp_response_error(response, rc,
                                 "deconvolution: deconvolve_run failed");
    }

    /* mu 留作缓存，先清掉上一次的 */
    dec_clear_cache(s);
    s->cache_mu = mu;

    /* phi 与 peaks 的所有权转移给 response */
    response->deconvolved = result.phi;
    response->n_deconvolved = n;
    response->peaks = result.peaks;
    response->status = SP_OK;
    return SP_OK;
}

static void dec_destroy(sp_module_t *module)
{
    if (!module)
        return;
    dec_clear_cache((dec_state_t *)module->state);
    sp_free(module->state);
    module->state = NULL;
}

sp_status_t sp_create_deconvolution(sp_context_t *ctx, sp_module_t **out)
{
    sp_module_t *m;
    dec_state_t *s;

    if (!ctx || !out)
        return SP_ERR_INVALID_ARG;
    m = (sp_module_t *)sp_calloc(1, sizeof(sp_module_t));
    s = (dec_state_t *)sp_calloc(1, sizeof(dec_state_t));
    if (!m || !s) {
        sp_free(m);
        sp_free(s);
        return SP_ERR_NO_MEMORY;
    }
    m->name = "deconvolution";
    m->kind = SP_MODULE_DECONVOLUTION;
    m->process = dec_process;
    m->destroy = dec_destroy;
    m->state = s;
    m->context = ctx;
    *out = m;
    return SP_OK;
}

/* ---------------- src/sp_identify.c ---------------- */

/* sp_identify.c
 *
 * 核素识别模块。把输入谱重采样到等间隔能量轴，复用反卷积得到峰表，
 * 再按应用场景标签取库视图，构造期望面积矩阵 M，用带 L1 惩罚的 FISTA
 * 选候选核素、在子集上无惩罚重估并逐个剪枝，最后给出活度、强度与置信度。
 * 算法口径与 specpipe/identify.py 一致。
 */

/* identify.py 里固定下来的数值口径 */
#define ID_FISTA_ITERS      4000    /* FISTA 迭代轮数 */
#define ID_POWER_ITERS      200     /* 求 Lipschitz 常数的幂迭代轮数 */
#define ID_L_FLOOR          1e-12   /* 最大特征值下限 */
#define ID_SUPPORT_REL      1e-8    /* 粗筛相对阈值 */
#define ID_REG              1e-9    /* 协方差求逆失败时的对角正则 */
#define ID_VAR_FLOOR        1e-12   /* 方差对角线下限 */
#define ID_STRENGTH_FLOOR   1e-12   /* 相对强度分母下限 */
#define ID_SA_FLOOR         1e-12   /* sA_total 下限，防止权重除零 */

/* 幂迭代求 X^T X 的最大特征值，作为 FISTA 的 Lipschitz 常数 L。
   X 为 P*s 行优先矩阵；v/tmp/w 由调用者提供的工作区，避免重复分配。 */
static double id_lipschitz(const double *X, int P, int s,
                           double *v, double *tmp, double *w)
{
    double nrm, lambda;
    for (int k = 0; k < s; ++k)
        v[k] = 1.0 / sqrt((double)s);
    for (int it = 0; it < ID_POWER_ITERS; ++it) {
        for (int i = 0; i < P; ++i) {
            double acc = 0.0;
            for (int k = 0; k < s; ++k)
                acc += X[(size_t)i * s + k] * v[k];
            tmp[i] = acc;
        }
        nrm = 0.0;
        for (int k = 0; k < s; ++k) {
            double acc = 0.0;
            for (int i = 0; i < P; ++i)
                acc += X[(size_t)i * s + k] * tmp[i];
            w[k] = acc;
            nrm += acc * acc;
        }
        nrm = sqrt(nrm);
        if (!(nrm > 0.0))
            break;
        for (int k = 0; k < s; ++k)
            v[k] = w[k] / nrm;
    }
    /* lambda = ||X v||^2，即收敛方向上的瑞利商 */
    lambda = 0.0;
    for (int i = 0; i < P; ++i) {
        double acc = 0.0;
        for (int k = 0; k < s; ++k)
            acc += X[(size_t)i * s + k] * v[k];
        lambda += acc * acc;
    }
    return lambda > ID_L_FLOOR ? lambda : ID_L_FLOOR;
}

/* FISTA 求 min 0.5||X u - y||^2 + lam*sum(u)，u >= 0。
   步长取 1/L，u 为长度 s 的输出数组，由调用者分配。 */
static sp_status_t id_fista(const double *X, int P, int s, const double *y,
                            double lam, double *u)
{
    sp_status_t rc = SP_OK;
    double L, t = 1.0;
    double *v = NULL, *tmp = NULL, *w = NULL;
    double *z = NULL, *u_new = NULL, *r = NULL, *grad = NULL;

    v = (double *)sp_malloc((size_t)s * sizeof(double));
    w = (double *)sp_malloc((size_t)s * sizeof(double));
    z = (double *)sp_calloc((size_t)s, sizeof(double));
    u_new = (double *)sp_malloc((size_t)s * sizeof(double));
    grad = (double *)sp_malloc((size_t)s * sizeof(double));
    tmp = (double *)sp_malloc((size_t)P * sizeof(double));
    r = (double *)sp_malloc((size_t)P * sizeof(double));
    if (!v || !w || !z || !u_new || !grad || !tmp || !r) {
        rc = SP_ERR_NO_MEMORY;
        goto cleanup;
    }

    L = id_lipschitz(X, P, s, v, tmp, w);
    for (int k = 0; k < s; ++k) {
        u[k] = 0.0;
        z[k] = 0.0;
    }
    for (int it = 0; it < ID_FISTA_ITERS; ++it) {
        double t_new, beta;
        /* r = X z - y */
        for (int i = 0; i < P; ++i) {
            double acc = -y[i];
            for (int k = 0; k < s; ++k)
                acc += X[(size_t)i * s + k] * z[k];
            r[i] = acc;
        }
        /* grad = X^T r */
        for (int k = 0; k < s; ++k) {
            double acc = 0.0;
            for (int i = 0; i < P; ++i)
                acc += X[(size_t)i * s + k] * r[i];
            grad[k] = acc;
        }
        /* u_new = max(z - (grad+lam)/L, 0) */
        for (int k = 0; k < s; ++k) {
            double val = z[k] - (grad[k] + lam) / L;
            u_new[k] = val > 0.0 ? val : 0.0;
        }
        t_new = (1.0 + sqrt(1.0 + 4.0 * t * t)) / 2.0;
        beta = (t - 1.0) / t_new;
        /* z 用旧的 u，随后把 u 更新为 u_new，逐元素进行等价 */
        for (int k = 0; k < s; ++k) {
            z[k] = u_new[k] + beta * (u_new[k] - u[k]);
            u[k] = u_new[k];
        }
        t = t_new;
    }

cleanup:
    sp_free(v); sp_free(w); sp_free(z); sp_free(u_new);
    sp_free(grad); sp_free(tmp); sp_free(r);
    return rc;
}

/* 在当前 support 上以 lam=0 重估：Xs、a_s、z 三块内存的所有权交给 out。
   G = Xs^T Xs，cov 取其逆（奇异时给 G 加 ID_REG*I 再求一次）。 */
static sp_status_t id_refit(const double *Xn, int P, int L,
                            const int *support, int s, const double *y,
                            double **Xs_out, double **a_s_out, double **z_out)
{
    sp_status_t rc = SP_OK;
    double *Xs = NULL, *a_s = NULL, *G = NULL, *cov = NULL, *z = NULL;

    *Xs_out = NULL;
    *a_s_out = NULL;
    *z_out = NULL;
    Xs = (double *)sp_malloc((size_t)P * s * sizeof(double));
    a_s = (double *)sp_calloc((size_t)s, sizeof(double));
    G = (double *)sp_calloc((size_t)s * s, sizeof(double));
    cov = (double *)sp_malloc((size_t)s * s * sizeof(double));
    z = (double *)sp_malloc((size_t)s * sizeof(double));
    if (!Xs || !a_s || !G || !cov || !z) {
        rc = SP_ERR_NO_MEMORY;
        goto cleanup;
    }

    /* Xs = Xn[:, support] */
    for (int i = 0; i < P; ++i)
        for (int k = 0; k < s; ++k)
            Xs[(size_t)i * s + k] = Xn[(size_t)i * L + support[k]];

    rc = id_fista(Xs, P, s, y, 0.0, a_s);
    if (rc != SP_OK)
        goto cleanup;

    for (int k = 0; k < s; ++k) {
        for (int l = 0; l < s; ++l) {
            double acc = 0.0;
            for (int i = 0; i < P; ++i)
                acc += Xs[(size_t)i * s + k] * Xs[(size_t)i * s + l];
            G[(size_t)k * s + l] = acc;
        }
    }
    if (sp_matrix_inverse(G, s, cov) != SP_OK) {
        for (int k = 0; k < s; ++k)
            G[(size_t)k * s + k] += ID_REG;
        if (sp_matrix_inverse(G, s, cov) != SP_OK) {
            rc = SP_ERR_NOT_CONVERGED;
            goto cleanup;
        }
    }
    for (int k = 0; k < s; ++k) {
        double d = cov[(size_t)k * s + k];
        if (!(d > ID_VAR_FLOOR))
            d = ID_VAR_FLOOR;
        z[k] = a_s[k] / sqrt(d);
    }

    *Xs_out = Xs; Xs = NULL;
    *a_s_out = a_s; a_s = NULL;
    *z_out = z; z = NULL;

cleanup:
    sp_free(Xs); sp_free(a_s); sp_free(G); sp_free(cov); sp_free(z);
    return rc;
}

/* 强线覆盖复核：候选核素的可见强线里，是否有足够比例被观测峰覆盖。
   与 identify.py 的 _covered 一致，线取库视图里属于该列的全部线。 */
static int id_covered(sp_context_t *ctx, const sp_lib_view_t *view,
                      int col, const double *peaks, int P)
{
    double ref = 0.0;
    int nvis = 0, hit = 0;

    for (int t = 0; t < view->n_lines; ++t) {
        if (view->lines[t].column != col)
            continue;
        double v = view->lines[t].intensity * sp_eff(ctx, view->lines[t].E_keV);
        if (v > ref)
            ref = v;
    }
    for (int t = 0; t < view->n_lines; ++t) {
        if (view->lines[t].column != col)
            continue;
        double v = view->lines[t].intensity * sp_eff(ctx, view->lines[t].E_keV);
        if (ref > 0.0 && v / ref >= ctx->cfg.visible_fraction)
            ++nvis;
    }
    if (nvis < 3)
        return 1;   /* 可见强线太少，不据此剔除 */
    for (int t = 0; t < view->n_lines; ++t) {
        double eg, v, win;
        if (view->lines[t].column != col)
            continue;
        eg = view->lines[t].E_keV;
        v = view->lines[t].intensity * sp_eff(ctx, eg);
        if (!(ref > 0.0 && v / ref >= ctx->cfg.visible_fraction))
            continue;
        win = fmax(3.0 * hypot(0.3, 0.15 * sp_fwhm(ctx, eg)), 1.0);
        for (int i = 0; i < P; ++i) {
            if (fabs(peaks[i] - eg) < win) {
                ++hit;
                break;
            }
        }
    }
    return (double)hit / (double)nvis >= ctx->cfg.missing_check;
}

static int id_cmp_nuclide(const void *a, const void *b)
{
    double x = ((const sp_nuclide_t *)a)->strength_counts;
    double y = ((const sp_nuclide_t *)b)->strength_counts;
    return (x > y) ? -1 : ((x < y) ? 1 : 0);   /* 强度降序 */
}

/* 退化结果：没有核素入选时把字段填好。list_all 为真表示所有观测峰都算
   未解释峰，max_standardized_residual 取 max|y|（对应 resid=y）。 */
static sp_status_t id_finish_empty(sp_nuclide_list_t *nl, int P,
                                   const double *peaks, const double *y,
                                   int list_all)
{
    nl->n = 0;
    nl->items = NULL;
    if (list_all && P > 0) {
        double *tmp = (double *)sp_malloc((size_t)P * sizeof(double));
        if (!tmp)
            return SP_ERR_NO_MEMORY;
        nl->unexplained_peaks_keV = tmp;
        nl->n_unexplained = P;
        for (int i = 0; i < P; ++i)
            nl->unexplained_peaks_keV[i] = peaks[i];
        {
            double m = 0.0;
            for (int i = 0; i < P; ++i)
                m = fmax(m, fabs(y[i]));
            nl->max_standardized_residual = m;
        }
    } else {
        nl->n_unexplained = 0;
        nl->unexplained_peaks_keV = NULL;
        nl->max_standardized_residual = 0.0;
    }
    return SP_OK;
}

/* 识别核心：输入库视图与反卷积峰表，输出新分配的 nuclides 列表。 */
static sp_status_t id_core(sp_context_t *ctx, const sp_lib_view_t *view,
                           const sp_peak_list_t *raw,
                           sp_nuclide_list_t **out)
{
    sp_status_t rc = SP_OK;
    sp_nuclide_list_t *nl = NULL;
    int nraw, P = 0, L, nw, nex = 0;
    int *drop = NULL, *keep = NULL;
    double *peaks = NULL, *area = NULL, *sE = NULL, *sA = NULL;
    double *w = NULL, *y = NULL;
    double *M = NULL, *X = NULL, *Xn = NULL, *scale = NULL;
    double *coarse = NULL;
    int *support = NULL, ns = 0;
    double *Xs = NULL, *a_s = NULL, *z = NULL;
    double *activity = NULL, *strength = NULL, *resid = NULL;
    sp_nuclide_t *items = NULL;
    double *unexplained = NULL;
    int nun = 0;
    double maxres = 0.0;

    if (!out)
        return SP_ERR_INVALID_ARG;
    *out = NULL;
    if (!ctx || !view || !raw)
        return SP_ERR_INVALID_ARG;

    L = view->n_nuclides;
    nraw = raw->n > 0 ? raw->n : 0;

    nl = (sp_nuclide_list_t *)sp_calloc(1, sizeof(sp_nuclide_list_t));
    if (!nl)
        return SP_ERR_NO_MEMORY;
    nl->library_size = L;
    nl->n_peaks_raw = nraw;

    /* 1. artifact 过滤：落在任一 [lo,hi] 内的峰作为负向知识剔除 */
    nw = ctx->cfg.n_artifact_windows;
    if (nw > SP_MAX_ARTIFACT_WINDOWS)
        nw = SP_MAX_ARTIFACT_WINDOWS;
    if (nw < 0)
        nw = 0;
    if (nraw > 0) {
        drop = (int *)sp_calloc((size_t)nraw, sizeof(int));
        keep = (int *)sp_malloc((size_t)nraw * sizeof(int));
        if (!drop || !keep) {
            rc = SP_ERR_NO_MEMORY;
            goto cleanup;
        }
        for (int i = 0; i < nraw; ++i) {
            double E = raw->items[i].E_keV;
            for (int j = 0; j < nw; ++j) {
                if (E >= ctx->cfg.artifact_windows_keV[j][0] &&
                    E <= ctx->cfg.artifact_windows_keV[j][1]) {
                    drop[i] = 1;
                    break;
                }
            }
        }
        for (int i = 0; i < nraw; ++i) {
            if (drop[i])
                ++nex;
            else
                keep[P++] = i;
        }
    }
    nl->n_excluded = nex;
    nl->n_peaks = P;
    if (nex > 0) {
        nl->excluded_artifact_peaks_keV =
            (double *)sp_malloc((size_t)nex * sizeof(double));
        if (!nl->excluded_artifact_peaks_keV) {
            rc = SP_ERR_NO_MEMORY;
            goto cleanup;
        }
        {
            int e = 0;
            for (int i = 0; i < nraw; ++i)
                if (drop[i])
                    nl->excluded_artifact_peaks_keV[e++] = raw->items[i].E_keV;
        }
    }

    /* 2. 无峰退化分支 */
    if (P == 0) {
        rc = id_finish_empty(nl, 0, NULL, NULL, 0);
        if (rc == SP_OK) {
            *out = nl;
            nl = NULL;
        }
        goto cleanup;
    }

    /* 保留下来的峰，逐项取能量、面积、能量误差与总面积误差 */
    peaks = (double *)sp_malloc((size_t)P * sizeof(double));
    area = (double *)sp_malloc((size_t)P * sizeof(double));
    sE = (double *)sp_malloc((size_t)P * sizeof(double));
    sA = (double *)sp_malloc((size_t)P * sizeof(double));
    w = (double *)sp_malloc((size_t)P * sizeof(double));
    y = (double *)sp_malloc((size_t)P * sizeof(double));
    if (!peaks || !area || !sE || !sA || !w || !y) {
        rc = SP_ERR_NO_MEMORY;
        goto cleanup;
    }
    for (int k = 0; k < P; ++k) {
        const sp_peak_t *p = &raw->items[keep[k]];
        peaks[k] = p->E_keV;
        area[k] = p->area;
        sE[k] = p->sE_keV;
        sA[k] = p->sA_total;
        w[k] = 1.0 / (sA[k] > ID_SA_FLOOR ? sA[k] : ID_SA_FLOOR);
        y[k] = area[k] * w[k];
    }

    /* 库视图为空时也按 support 为空处理 */
    if (L == 0) {
        rc = id_finish_empty(nl, P, peaks, y, 1);
        if (rc == SP_OK) {
            *out = nl;
            nl = NULL;
        }
        goto cleanup;
    }

    /* 3. 构造 M[P][L]：库线按发射几率、效率与峰形权重折算到观测峰上 */
    M = (double *)sp_calloc((size_t)P * L, sizeof(double));
    X = (double *)sp_malloc((size_t)P * L * sizeof(double));
    Xn = (double *)sp_malloc((size_t)P * L * sizeof(double));
    scale = (double *)sp_malloc((size_t)L * sizeof(double));
    if (!M || !X || !Xn || !scale) {
        rc = SP_ERR_NO_MEMORY;
        goto cleanup;
    }
    for (int i = 0; i < P; ++i) {
        double E = peaks[i];
        double sigma = hypot(sE[i], 0.15 * sp_fwhm(ctx, E));
        double width = fmax(ctx->cfg.k_window * sigma, ctx->cfg.floor_keV);
        int lo = sp_lib_line_lower_bound(view->lines, view->n_lines, E - width);
        int hi = sp_lib_line_lower_bound(view->lines, view->n_lines, E + width);
        for (int t = lo; t < hi; ++t) {
            double eg = view->lines[t].E_keV;
            double I = view->lines[t].intensity;
            int col = view->lines[t].column;
            double shape = fmax(sp_fwhm(ctx, eg) / 2.355, 0.3);
            double d = (E - eg) / shape;
            double weight = exp(-0.5 * d * d);
            /* 效率直接乘进矩阵元素，不作事后修正 */
            if (col >= 0 && col < L)
                M[(size_t)i * L + col] += I * sp_eff(ctx, eg) * weight;
        }
    }

    /* 4. 加权与列归一化：X=M*w，y=area*w，Xn=X/scale */
    for (int i = 0; i < P; ++i)
        for (int j = 0; j < L; ++j)
            X[(size_t)i * L + j] = M[(size_t)i * L + j] * w[i];
    for (int j = 0; j < L; ++j) {
        double s2 = 0.0;
        for (int i = 0; i < P; ++i)
            s2 += X[(size_t)i * L + j] * X[(size_t)i * L + j];
        double sc = sqrt(s2);
        scale[j] = (sc == 0.0) ? 1.0 : sc;   /* 零列置 1 */
    }
    for (int i = 0; i < P; ++i)
        for (int j = 0; j < L; ++j)
            Xn[(size_t)i * L + j] = X[(size_t)i * L + j] / scale[j];

    /* 5. 粗筛：L1 惩罚的 FISTA */
    coarse = (double *)sp_calloc((size_t)L, sizeof(double));
    if (!coarse) {
        rc = SP_ERR_NO_MEMORY;
        goto cleanup;
    }
    rc = id_fista(Xn, P, L, y, ctx->cfg.lam, coarse);
    if (rc != SP_OK)
        goto cleanup;

    /* 6. support 粗筛阈值与强线覆盖复核 */
    support = (int *)sp_malloc((size_t)L * sizeof(int));
    if (!support) {
        rc = SP_ERR_NO_MEMORY;
        goto cleanup;
    }
    {
        double cmax = 0.0;
        for (int j = 0; j < L; ++j)
            cmax = fmax(cmax, coarse[j]);
        double thr = ID_SUPPORT_REL * fmax(cmax, 1.0);
        for (int j = 0; j < L; ++j)
            if (coarse[j] > thr)
                support[ns++] = j;
    }
    if (ctx->cfg.missing_check > 0.0 && ns > 0) {
        int kept = 0;
        for (int k = 0; k < ns; ++k) {
            if (id_covered(ctx, view, support[k], peaks, P))
                support[kept++] = support[k];
        }
        ns = kept;
    }

    /* 7. 剪枝循环：子集上重估，逐个删去 z 最小的列 */
    while (ns > 0) {
        double *xs = NULL, *as = NULL, *zz = NULL;
        int imin = 0;
        rc = id_refit(Xn, P, L, support, ns, y, &xs, &as, &zz);
        if (rc != SP_OK) {
            sp_free(xs); sp_free(as); sp_free(zz);
            goto cleanup;
        }
        for (int k = 1; k < ns; ++k)
            if (zz[k] < zz[imin])
                imin = k;
        if (zz[imin] >= ctx->cfg.z_min) {
            Xs = xs; a_s = as; z = zz;   /* 保留通过的那组结果 */
            break;
        }
        sp_free(xs); sp_free(as); sp_free(zz);
        for (int k = imin; k < ns - 1; ++k)
            support[k] = support[k + 1];
        --ns;
    }

    /* 7b. 共线单峰核素抑制。某核素若仅由一个峰支撑，而该峰落在另一个
       更强核素的特征线邻域内，这个峰应归给更强核素，不单独报出该核素。
       Co57 的 136.47 keV 伴随峰据此参与确认，避免 99mTc 的 140.511 keV
       这类单线核素把伴随峰当成独立证据。逐次剔除后在剩余 support 上重估。 */
    while (ns > 1) {
        int drop = -1;
        for (int k = 0; k < ns && drop < 0; ++k) {
            int matched = 0;
            int onlyPeak = -1;
            double ak = a_s[k] / (scale[support[k]] > 0.0 ? scale[support[k]] : 1.0);
            for (int i = 0; i < P; ++i) {
                if (M[(size_t)i * L + (size_t)support[k]] > 0.0) {
                    ++matched;
                    onlyPeak = i;
                }
            }
            if (matched != 1 || onlyPeak < 0) continue;
            const double Ep = peaks[onlyPeak];
            const double win = fmax(2.0 * sp_fwhm(ctx, Ep), 4.0);
            for (int j = 0; j < ns && drop < 0; ++j) {
                if (j == k) continue;
                const double aj = a_s[j] / (scale[support[j]] > 0.0
                                             ? scale[support[j]] : 1.0);
                if (aj <= ak) continue;
                for (int t = 0; t < view->n_lines; ++t) {
                    if (view->lines[t].column != support[j]) continue;
                    if (fabs(view->lines[t].E_keV - Ep) <= win) {
                        drop = k;
                        break;
                    }
                }
            }
        }
        if (drop < 0) break;
        for (int m = drop; m < ns - 1; ++m) support[m] = support[m + 1];
        --ns;
        sp_free(Xs); sp_free(a_s); sp_free(z);
        Xs = NULL; a_s = NULL; z = NULL;
        rc = id_refit(Xn, P, L, support, ns, y, &Xs, &a_s, &z);
        if (rc != SP_OK) goto cleanup;
    }

    /* 8. support 为空的退化分支 */
    if (ns == 0) {
        rc = id_finish_empty(nl, P, peaks, y, 1);
        if (rc == SP_OK) {
            *out = nl;
            nl = NULL;
        }
        goto cleanup;
    }

    /* 9. 最终输出：活度还原、强度、残差、置信度与匹配峰 */
    activity = (double *)sp_malloc((size_t)ns * sizeof(double));
    strength = (double *)sp_malloc((size_t)ns * sizeof(double));
    resid = (double *)sp_malloc((size_t)P * sizeof(double));
    items = (sp_nuclide_t *)sp_calloc((size_t)ns, sizeof(sp_nuclide_t));
    if (!activity || !strength || !resid || !items) {
        rc = SP_ERR_NO_MEMORY;
        goto cleanup;
    }
    for (int k = 0; k < ns; ++k)
        activity[k] = a_s[k] / scale[support[k]];

    for (int i = 0; i < P; ++i) {
        double pred = 0.0;
        for (int k = 0; k < ns; ++k)
            pred += X[(size_t)i * L + support[k]] * activity[k];
        resid[i] = y[i] - pred;   /* resid = y - X[:,support] @ a */
    }

    {
        double smax = ID_STRENGTH_FLOOR;
        for (int k = 0; k < ns; ++k) {
            double s = 0.0;
            for (int i = 0; i < P; ++i)
                s += M[(size_t)i * L + support[k]] * activity[k];
            strength[k] = s;
            if (s > smax)
                smax = s;
        }
        for (int k = 0; k < ns; ++k) {
            int j = support[k];
            snprintf(items[k].name, SP_MAX_NAME, "%s", view->names[j]);
            items[k].activity = activity[k];
            items[k].strength_counts = strength[k];
            items[k].relative_strength = strength[k] / smax;
            items[k].z = z[k];
            items[k].confidence = erf(z[k] / sqrt(2.0));
            items[k].n_matched = 0;
            for (int i = 0; i < P; ++i) {
                if (M[(size_t)i * L + j] > 0.0 &&
                    items[k].n_matched < SP_MAX_MATCHED_PEAKS)
                    items[k].matched_peaks_keV[items[k].n_matched++] = peaks[i];
            }
        }
    }
    if (ns > 1)
        qsort(items, (size_t)ns, sizeof(sp_nuclide_t), id_cmp_nuclide);

    /* 未解释峰：|resid| 超过阈值的观测峰 */
    for (int i = 0; i < P; ++i)
        if (fabs(resid[i]) > ctx->cfg.resid_max)
            ++nun;
    if (nun > 0) {
        unexplained = (double *)sp_malloc((size_t)nun * sizeof(double));
        if (!unexplained) {
            rc = SP_ERR_NO_MEMORY;
            goto cleanup;
        }
        {
            int e = 0;
            for (int i = 0; i < P; ++i)
                if (fabs(resid[i]) > ctx->cfg.resid_max)
                    unexplained[e++] = peaks[i];
        }
    }
    for (int i = 0; i < P; ++i)
        if (fabs(resid[i]) > maxres)
            maxres = fabs(resid[i]);

    /* 共线组 corr_max 只作诊断，头文件没有对应字段，这里不输出 */
    nl->n = ns;
    nl->items = items; items = NULL;
    nl->n_unexplained = nun;
    nl->unexplained_peaks_keV = unexplained; unexplained = NULL;
    nl->max_standardized_residual = maxres;
    *out = nl; nl = NULL;

cleanup:
    sp_free(drop); sp_free(keep);
    sp_free(peaks); sp_free(area); sp_free(sE); sp_free(sA);
    sp_free(w); sp_free(y);
    sp_free(M); sp_free(X); sp_free(Xn); sp_free(scale);
    sp_free(coarse); sp_free(support);
    sp_free(Xs); sp_free(a_s); sp_free(z);
    sp_free(activity); sp_free(strength); sp_free(resid);
    sp_free(items); sp_free(unexplained);
    if (nl)
        sp_nuclide_list_free(nl);
    return rc;
}

/* ------------------------------ 模块封装 ------------------------------ */

typedef struct {
    double *cache_axis;   /* 最近一次重采样的能量轴谱，供 RESET 清空 */
    int n_axis;
} id_state_t;

static void id_clear_cache(id_state_t *s)
{
    if (!s)
        return;
    sp_free(s->cache_axis);
    s->cache_axis = NULL;
    s->n_axis = 0;
}

static sp_status_t id_process(sp_module_t *module,
                              const sp_request_t *request,
                              sp_response_t *response)
{
    id_state_t *s;
    sp_context_t *ctx;
    sp_deconv_result_t result;
    sp_lib_view_t view;
    sp_nuclide_list_t *nuclides = NULL;
    double *mu = NULL;
    int n, view_ok = 0;
    const char *msg = NULL;
    sp_status_t rc = SP_OK;

    if (!module || !request || !response)
        return SP_ERR_INVALID_ARG;
    sp_response_init(response);
    s = (id_state_t *)module->state;

    if (request->op == SP_OP_RESET) {
        id_clear_cache(s);
        return SP_OK;
    }
    if (request->op != SP_OP_RUN)
        return sp_response_error(response, SP_ERR_UNSUPPORTED,
                                 "identification: unsupported operation");
    if (!module->context || !request->spectrum || !s)
        return sp_response_error(response, SP_ERR_INVALID_ARG,
                                 "identification: missing context or spectrum");

    ctx = module->context;
    n = ctx->cfg.n_channels;
    if (n <= 0)
        return sp_response_error(response, SP_ERR_BAD_STATE,
                                 "identification: invalid n_channels");

    memset(&result, 0, sizeof(result));
    memset(&view, 0, sizeof(view));

    mu = (double *)sp_malloc((size_t)n * sizeof(double));
    if (!mu)
        return sp_response_error(response, SP_ERR_NO_MEMORY,
                                 "identification: out of memory");
    rc = sp_spectrum_to_axis(ctx, request->spectrum, mu);
    if (rc != SP_OK) {
        msg = "identification: spectrum_to_axis failed";
        goto fail;
    }
    rc = sp_deconvolve_run(ctx, mu, &result);
    if (rc != SP_OK) {
        msg = "identification: deconvolve_run failed";
        goto fail;
    }
    rc = sp_lib_view_build(ctx, request->applications,
                           request->n_applications, &view);
    if (rc != SP_OK) {
        msg = "identification: lib_view_build failed";
        goto fail;
    }
    view_ok = 1;
    rc = id_core(ctx, &view, result.peaks, &nuclides);
    if (rc != SP_OK) {
        msg = "identification: core failed";
        goto fail;
    }

    /* 本次重采样谱留作缓存，先清掉上一次的 */
    id_clear_cache(s);
    s->cache_axis = mu; mu = NULL;
    s->n_axis = n;

    response->nuclides = nuclides;   /* 所有权转移给 response */
    response->status = SP_OK;
    goto cleanup;

fail:
    if (nuclides) {
        sp_nuclide_list_free(nuclides);
        nuclides = NULL;
    }
    sp_response_error(response, rc, msg ? msg : "identification: failed");

cleanup:
    sp_free(mu);
    sp_deconv_result_free(&result);   /* 释放反卷积中间结果 */
    if (view_ok)
        sp_lib_view_free(&view);
    return rc;
}

static void id_destroy(sp_module_t *module)
{
    if (!module)
        return;
    id_clear_cache((id_state_t *)module->state);
    sp_free(module->state);
    module->state = NULL;
}

int sp_match_peak_nuclides(double keV, double tolerance_keV,
                           sp_peak_match_t *out, int max_out)
{
    if (!out || max_out <= 0 || tolerance_keV <= 0.0 || !(keV > 0.0))
        return 0;

    /* 内置线表共 66 种核素、225 条主线，候选数组按这个规模留出余量。 */
    enum { kCandidates = 512 };
    sp_peak_match_t cand[kCandidates];
    int n = 0;
    for (int i = 0; i < sp_lib_entries_count; ++i) {
        const sp_lib_entry_t *e = &sp_lib_entries[i];
        for (int j = 0; j < e->n_lines; ++j) {
            const double line = e->lines[2 * j];
            const double delta = fabs(line - keV);
            if (delta > tolerance_keV || n >= kCandidates) continue;
            sp_peak_match_t *c = &cand[n++];
            memset(c, 0, sizeof(*c));
            snprintf(c->nuclide, SP_MAX_NAME, "%s", e->name);
            c->line_keV = line;
            c->intensity = e->lines[2 * j + 1];
            c->delta_keV = delta;
        }
    }

    /* 插入排序：先按能量偏差升序，偏差相同时发射几率高的排前面。 */
    for (int a = 1; a < n; ++a) {
        sp_peak_match_t key = cand[a];
        int b = a - 1;
        while (b >= 0 &&
               (cand[b].delta_keV > key.delta_keV ||
                (cand[b].delta_keV == key.delta_keV &&
                 cand[b].intensity < key.intensity))) {
            cand[b + 1] = cand[b];
            --b;
        }
        cand[b + 1] = key;
    }

    const int m = n < max_out ? n : max_out;
    if (m > 0) memcpy(out, cand, (size_t)m * sizeof(*out));
    return m;
}

int sp_nuclide_lines(const char *nuclide, sp_nuclide_line_t *out, int max_out)
{
    if (!nuclide || !out || max_out <= 0)
        return 0;

    for (int i = 0; i < sp_lib_entries_count; ++i) {
        const sp_lib_entry_t *e = &sp_lib_entries[i];
        if (strcmp(e->name, nuclide) != 0)
            continue;

        const int n = e->n_lines < max_out ? e->n_lines : max_out;
        for (int j = 0; j < n; ++j) {
            out[j].E_keV = e->lines[2 * j];
            out[j].intensity = e->lines[2 * j + 1];
        }
        /* 生成表一般已按能量升序，仍在此排序，避免表顺序调整后输出乱序。 */
        for (int a = 1; a < n; ++a) {
            sp_nuclide_line_t key = out[a];
            int b = a - 1;
            while (b >= 0 && out[b].E_keV > key.E_keV) {
                out[b + 1] = out[b];
                --b;
            }
            out[b + 1] = key;
        }
        return n;
    }
    return 0;
}

sp_status_t sp_create_identification(sp_context_t *ctx, sp_module_t **out)
{
    sp_module_t *m;
    id_state_t *s;

    if (!ctx || !out)
        return SP_ERR_INVALID_ARG;
    m = (sp_module_t *)sp_calloc(1, sizeof(sp_module_t));
    s = (id_state_t *)sp_calloc(1, sizeof(id_state_t));
    if (!m || !s) {
        sp_free(m);
        sp_free(s);
        return SP_ERR_NO_MEMORY;
    }
    m->name = "identification";
    m->kind = SP_MODULE_IDENTIFICATION;
    m->process = id_process;
    m->destroy = id_destroy;
    m->state = s;
    m->context = ctx;
    *out = m;
    return SP_OK;
}

