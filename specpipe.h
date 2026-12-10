#ifndef SPECPIPE_H
#define SPECPIPE_H

/*
 * CZT 能谱分析 C 接口，版本 1.1.0。
 *
 * 所有功能模块使用同一个调用签名 sp_process，输入统一为道址数组与 count
 * 数组构成的 sp_spectrum_t。刻度模块分 ADD 与 FINALIZE 两步，其余模块用
 * RUN 一步完成。库本身不依赖 Qt，Qt5 程序通过 extern "C" 直接调用。
 *
 * 调用方创建 sp_context_t 并在结束时释放，模块由 sp_create_* 创建并交给
 * sp_module_free。每次 sp_process 之后调用 sp_response_free。响应里的
 * calibration 是上下文借出的只读视图，其余输出指针归本次响应所有。
 * message 指向库内静态字符串，调用方只读取，不释放。
 *
 * 库内没有全局可变状态，不同 sp_context_t 可在各自线程独立使用。同一个
 * 上下文以及挂在它上面的模块不保证并发安全，跨线程共享须由调用方串行化。
 *
 * sp_context_t 与 sp_module_t 为不透明类型，其余结构体为公开布局。公开
 * 结构体增删字段、改变字段含义或改变枚举取值须升主版本号。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SP_VERSION_MAJOR 1
#define SP_VERSION_MINOR 1
#define SP_VERSION_PATCH 0
#define SP_VERSION_STRING "1.1.0"
#define SP_MAX_NAME 32
#define SP_MAX_MATCHED_PEAKS 32
#define SP_MAX_ARTIFACT_WINDOWS 8
#define SP_MAX_CAL_FIT_POINTS 16

typedef enum {
    SP_OK = 0,
    SP_ERR_INVALID_ARG = -1,
    SP_ERR_NO_MEMORY = -2,
    SP_ERR_BAD_STATE = -3,
    SP_ERR_NOT_CONVERGED = -4,
    SP_ERR_IO = -5,
    SP_ERR_UNSUPPORTED = -6,
    SP_ERR_NO_DATA = -7
} sp_status_t;

typedef enum {
    SP_OP_ADD = 1,       /* 刻度：送入一个核素谱，内部只缓存样点 */
    SP_OP_FINALIZE = 2,  /* 刻度：谱已齐，统一计算刻度与响应矩阵 */
    SP_OP_RUN = 3,       /* 反卷积或识别：单次执行 */
    SP_OP_RESET = 4      /* 清空模块内部状态 */
} sp_op_t;

typedef enum {
    SP_MODULE_CALIBRATION = 1,
    SP_MODULE_DECONVOLUTION = 2,
    SP_MODULE_IDENTIFICATION = 3
} sp_module_kind_t;

/* 统一输入。channel 为道址，count 为对应计数，两者等长且按道址升序。
   道址可以稀疏，库内部按道宽重采样到等间隔能量轴。 */
typedef struct sp_spectrum {
    int n;
    const int32_t *channel;
    const double *count;
} sp_spectrum_t;

/* 刻度谱的先验信息。nuclide 给定时从内置线表取能量与发射几率；
   否则用 lines_keV 与 intensity 显式给出。activity 为源强标度，用于
   反推全能峰效率，小于等于 0 时该谱只参与能量与峰形刻度。 */
typedef struct sp_cal_info {
    const char *nuclide;
    int n_lines;
    const double *lines_keV;
    const double *intensity;
    double activity;
} sp_cal_info_t;

/* 按列压缩的响应矩阵。col_ptr[j]..col_ptr[j+1] 为第 j 列非零元，
   row_idx 为行号，val 为列和归一的 float。row_ptr/col_idx/val_t 是
   同一矩阵的按行视图，供反卷积的转置乘法使用。 */
typedef struct sp_matrix {
    int rows;
    int cols;
    size_t nnz;
    int32_t *col_ptr;
    int32_t *row_idx;
    float *val;
    int32_t *row_ptr;
    int32_t *col_idx;
    float *val_t;
} sp_matrix_t;

/* 刻度结果。能量刻度为 Y = energy_coef[0]*X + energy_coef[1]；
   shape_* 为峰形参数随能量的降幂多项式系数；eff_poly 为
   log(eps) 对 log(E/eff_ref_keV) 的三次多项式系数。 */
typedef struct sp_calibration {
    int n_channels;
    double min_keV;
    double bin_keV;
    double energy_coef[2];
    double shape_a[4];
    double shape_nu[2];
    double shape_m[2];
    double shape_shift[2];
    double eff_poly[4];
    double eff_ref_keV;
    double asym_eps;
    double max_abs_residual_keV;
    double max_relative_deviation;
    int n_points;
    int eff_valid;
    sp_matrix_t *response;
} sp_calibration_t;

/* 刻度模块每次 ADD 得到的峰拟合样点，供调用方绘制拟合曲线与峰表。
   area 为峰净面积，a、nu、m 与 shift_keV 为对称 Pearson-IV 峰形参数，
   fwhm_keV 由 a 与宽度因子换算，chi2_red 为该组拟合的约化卡方。 */
typedef struct sp_cal_fit_point {
    double E_nominal_keV;
    double E_fit_keV;
    double area;
    double a;
    double nu;
    double m;
    double shift_keV;
    double fwhm_keV;
    double chi2_red;
    /* 已知活度标度：activity>0 且 intensity>0 时，该峰作为效率幅度定标点。
       activity 用源强标度，intensity 为对应全能峰发射几率；两者为 0 时
       该峰只参与能量与峰形刻度，效率沿用当前预测曲线。 */
    double activity;
    double intensity;
} sp_cal_fit_point_t;

typedef struct sp_peak {
    double E_keV;
    double sE_keV;
    double area;
    double sA_stat;
    double sA_total;
    double sn;
} sp_peak_t;

typedef struct sp_peak_list {
    int n;
    sp_peak_t *items;
} sp_peak_list_t;

typedef struct sp_nuclide {
    char name[SP_MAX_NAME];
    double activity;
    double strength_counts;
    double relative_strength;
    double z;
    double confidence;
    int n_matched;
    double matched_peaks_keV[SP_MAX_MATCHED_PEAKS];
} sp_nuclide_t;

/* 峰能量与内置线表的一次匹配结果。nuclide 为线表核素名，line_keV 为该
   条主线能量，intensity 为每衰变光子数，delta_keV 为与待测峰的绝对偏差。 */
typedef struct sp_peak_match {
    char nuclide[SP_MAX_NAME];
    double line_keV;
    double intensity;
    double delta_keV;
} sp_peak_match_t;

/* 内置线表中某个核素的一条主线。E_keV 为光子能量，intensity 为每衰变
   光子数。 */
typedef struct sp_nuclide_line {
    double E_keV;
    double intensity;
} sp_nuclide_line_t;

typedef struct sp_nuclide_list {
    int n;
    sp_nuclide_t *items;
    double max_standardized_residual;
    int n_unexplained;
    double *unexplained_peaks_keV;
    int library_size;
    int n_peaks_raw;
    int n_peaks;
    int n_excluded;
    double *excluded_artifact_peaks_keV;
} sp_nuclide_list_t;

/* 统一输出。各模块只填自己负责的字段，其余为空指针。
   刻度 FINALIZE 填 calibration；反卷积填 peaks 与 deconvolved；
   识别填 nuclides。调用方用 sp_response_free 释放本次输出。 */
typedef struct sp_response {
    sp_status_t status;
    const char *message;
    sp_calibration_t *calibration;
    sp_peak_list_t *peaks;
    double *deconvolved;
    int n_deconvolved;
    sp_nuclide_list_t *nuclides;
} sp_response_t;

/* 统一输入。applications 为识别标签组，NULL 或 n=0 时用默认组。 */
typedef struct sp_request {
    sp_op_t op;
    const sp_spectrum_t *spectrum;
    const sp_cal_info_t *info;
    const char *const *applications;
    int n_applications;
} sp_request_t;

typedef struct sp_config {
    int n_channels;
    double min_keV;
    double bin_keV;
    double fano;
    double pair_energy_eV;
    double noise_fwhm_keV_low;
    double anchors_keV[3];
    double anchors_relative_fwhm[3];
    int iterations;
    double smooth_sigma_channel;
    double prominence_fraction;
    double prominence_poisson_k;
    double min_energy_keV;
    double min_sigma;
    double area_systematic_fraction;
    double area_window_fwhm;
    double lam;
    double z_min;
    double corr_max;
    double resid_max;
    double missing_check;
    double k_window;
    double floor_keV;
    double visible_fraction;
    double artifact_windows_keV[SP_MAX_ARTIFACT_WINDOWS][2];
    int n_artifact_windows;
    double low_energy_cutoff_keV;
    double chi2_max;
    double symmetric_m;
    double window_fwhm_low;
    double window_fwhm_high;
    double model_mismatch_fraction;
    double a_fit_range_keV[2];
    int a_fit_points;
} sp_config_t;

typedef struct sp_context sp_context_t;
typedef struct sp_module sp_module_t;

typedef sp_status_t (*sp_process_fn)(sp_module_t *module,
                                     const sp_request_t *request,
                                     sp_response_t *response);
typedef void (*sp_destroy_fn)(sp_module_t *module);

/* 所有模块结构相同，调用方只持有 sp_module_t 指针。 */
struct sp_module {
    const char *name;
    sp_module_kind_t kind;
    sp_process_fn process;
    sp_destroy_fn destroy;
    void *state;
    sp_context_t *context;
};

sp_status_t sp_config_default(sp_config_t *cfg);
sp_status_t sp_context_create(sp_context_t **out, const sp_config_t *cfg);
void sp_context_free(sp_context_t *ctx);

/* 从 model_dir 读取 sp_efficiency.txt，文件第一行是五个数值，依次为参考
   能量 keV 与 log 效率三次多项式的四个系数。文件缺失或格式不符时返回
   SP_ERR_IO。核素线表在编译期由 tools/gen_tables.py 生成静态数组，运行时
   不从目录加载。未调用本函数且未完成刻度时，效率恒取 1.0。 */
sp_status_t sp_context_load_dir(sp_context_t *ctx, const char *model_dir);

sp_status_t sp_create_calibration(sp_context_t *ctx, sp_module_t **out);
sp_status_t sp_create_deconvolution(sp_context_t *ctx, sp_module_t **out);
sp_status_t sp_create_identification(sp_context_t *ctx, sp_module_t **out);

/* 读取刻度模块最近一次 ADD 的峰拟合样点，最多写入 n_max 条，返回实际条数。
   module 不是刻度模块、尚未成功 ADD 或参数无效时返回 0。数据由库内拷贝到
   调用方数组，调用方无需释放。 */
int sp_calibration_last_fit(const sp_module_t *module,
                            sp_cal_fit_point_t *out, int n_max);

/* 直接追加外部拟合得到的刻度样点。上层用自有峰拟合算法在原始谱上完成
   拟合后，把样点送入刻度模块，后续 FINALIZE 与内置拟合走同一条标定流程。
   按每张刻度谱逐次调用，调用前应由上层复位刻度模块。 */
sp_status_t sp_calibration_add_fit_points(sp_module_t *module,
                                          const sp_cal_fit_point_t *points,
                                          int n_points);

/* 对称 Pearson-IV 峰形，供调用方按样点参数重绘拟合曲线。x 与 mu 单位为
   keV，a 为宽度参数，nu 取 0 且 asym_eps 取 0 时为对称峰。 */
double sp_pearson4_shape(double x, double mu, double a, double nu,
                         double m, double asym_eps);

/* 读取上下文当前生效的宽度模型与效率曲线在给定能量处的取值。FWHM 单位
   keV，效率为相对值。绘制分辨率与效率响应曲线时直接取用，调用方不必重复
   实现三点分段 FWHM 与 log 效率多项式的求值顺序。 */
double sp_context_fwhm(const sp_context_t *ctx, double E_keV);
/* 用当前生效刻度结果的 shape_a/nu/m 多项式求分辨率。实测刻度存在时反映
   拟合结果，否则回退到 sp_context_fwhm 的解析模型。 */
double sp_context_calibrated_fwhm(const sp_context_t *ctx, double E_keV);
double sp_context_eff(const sp_context_t *ctx, double E_keV);

/* 统一调用入口，三个模块完全一致。 */
sp_status_t sp_process(sp_module_t *module, const sp_request_t *request,
                       sp_response_t *response);
void sp_module_free(sp_module_t *module);

void sp_response_free(sp_response_t *response);
void sp_matrix_free(sp_matrix_t *matrix);
void sp_calibration_free(sp_calibration_t *calibration);
void sp_peak_list_free(sp_peak_list_t *peaks);
void sp_nuclide_list_free(sp_nuclide_list_t *nuclides);

/* 用内置参数生成默认响应矩阵并注入上下文，不依赖任何刻度谱。能量刻度取
   恒等映射，峰形取对称 Pearson-IV，宽度由三点分段 FWHM 模型给出，效率
   曲线沿用 sp_context_load_dir 已载入的数据。程序启动调用一次即可直接
   解谱与核素识别；之后的刻度 FINALIZE 或 sp_context_set_calibration 会
   替换该矩阵。 */
sp_status_t sp_context_load_default_calibration(sp_context_t *ctx);

/* 上下文中的模型由刻度模块 FINALIZE 写入，之后反卷积与识别共用。本函数
   从传入的内存结构深拷贝一份注入上下文，适用于程序启动时由外部反序列化
   出刻度结果后装载，库本身不提供矩阵文件的读写接口。 */
sp_status_t sp_context_set_calibration(sp_context_t *ctx,
                                       const sp_calibration_t *calibration);
const sp_calibration_t *sp_context_calibration(const sp_context_t *ctx);

/* 在内置核素线表中查找与峰能量 keV 相差不超过 tolerance_keV 的核素，按
   能量偏差升序、发射几率降序排列，最多写出 max_out 条，返回实际条数。
   同一核素的多条线各自占一条；调用方负责去重。不依赖上下文与刻度状态。 */
int sp_match_peak_nuclides(double keV, double tolerance_keV,
                           sp_peak_match_t *out, int max_out);

/* 按线表核素名取出该核素的全部主线，按能量升序写出，最多 max_out 条，
   返回实际条数。核素名采用线表写法，例如 241Am；未收录或参数无效时
   返回 0。不依赖上下文与刻度状态。 */
int sp_nuclide_lines(const char *nuclide, sp_nuclide_line_t *out, int max_out);

const char *sp_status_message(sp_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* SPECPIPE_H */
