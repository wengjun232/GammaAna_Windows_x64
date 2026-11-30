/* 端到端对标测试：刻度两阶段、反卷积、识别，全部走统一 sp_process 接口。 */

#include "specpipe.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MAX_N 6000

typedef struct input_spectrum {
    int32_t channel[MAX_N];
    double count[MAX_N];
    int n;
} input_spectrum_t;

static double now_sec(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}

static int read_spectrum(const char *path, input_spectrum_t *s)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    s->n = 0;
    while (s->n < MAX_N &&
           fscanf(f, "%d %lf", &s->channel[s->n], &s->count[s->n]) == 2)
        ++s->n;
    fclose(f);
    return s->n > 0 ? 0 : -1;
}

static int read_activities(const char *path, char names[8][SP_MAX_NAME],
                           double *acts)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    while (n < 8 && fscanf(f, "%31s %lf", names[n], &acts[n]) == 2) ++n;
    fclose(f);
    return n;
}

static int read_expected(const char *path, char names[64][SP_MAX_NAME])
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    while (n < 64 && fscanf(f, "%31s", names[n]) == 1) ++n;
    fclose(f);
    return n;
}

static double activity_of(char names[8][SP_MAX_NAME], const double *acts,
                          int n, const char *nuclide)
{
    for (int i = 0; i < n; ++i)
        if (strcmp(names[i], nuclide) == 0) return acts[i];
    return 0.0;
}

static int expect_contains(char names[64][SP_MAX_NAME], int n, const char *s)
{
    for (int i = 0; i < n; ++i)
        if (strcmp(names[i], s) == 0) return 1;
    return 0;
}

static int found_contains(const sp_nuclide_list_t *lst, const char *s)
{
    for (int i = 0; i < lst->n; ++i)
        if (strcmp(lst->items[i].name, s) == 0) return 1;
    return 0;
}

static void check_matrix(const sp_calibration_t *cal)
{
    const sp_matrix_t *m = cal->response;
    if (!m) { printf("  矩阵为空\n"); return; }
    double lo = 1e30, hi = -1e30;
    for (int j = 0; j < m->cols; ++j) {
        double s = 0.0;
        for (int32_t k = m->col_ptr[j]; k < m->col_ptr[j + 1]; ++k)
            s += m->val[k];
        if (s < lo) lo = s;
        if (s > hi) hi = s;
    }
    printf("  响应矩阵 %d x %d，非零元 %zu，列和 %.8f 至 %.8f\n",
           m->rows, m->cols, m->nnz, lo, hi);
}

int main(int argc, char **argv)
{
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", argc > 1 ? argv[1] : "tests/data");
    char path[1024];

    sp_config_t cfg;
    sp_config_default(&cfg);
    sp_context_t *ctx = NULL;
    if (sp_context_create(&ctx, &cfg) != SP_OK) {
        printf("上下文创建失败\n");
        return 1;
    }

    sp_module_t *mods[3] = {NULL, NULL, NULL};
    if (sp_create_calibration(ctx, &mods[0]) != SP_OK
        || sp_create_deconvolution(ctx, &mods[1]) != SP_OK
        || sp_create_identification(ctx, &mods[2]) != SP_OK) {
        printf("模块创建失败\n");
        return 1;
    }

    char anames[8][SP_MAX_NAME];
    double acts[8];
    int nact = 0;
    snprintf(path, sizeof(path), "%s/activity.txt", dir);
    nact = read_activities(path, anames, acts);
    printf("源强记录 %d 条\n", nact);

    const char *cal_ids[4] = {"241Am", "57Co", "137Cs", "60Co"};
    const char *cal_nuc[4] = {"241Am", "57Co", "137Cs", "60Co"};
    double t0 = now_sec();

    for (int i = 0; i < 4; ++i) {
        input_spectrum_t spec;
        snprintf(path, sizeof(path), "%s/cal_%s.txt", dir, cal_ids[i]);
        if (read_spectrum(path, &spec) != 0) {
            printf("读取 %s 失败\n", path);
            return 1;
        }
        sp_spectrum_t in = {spec.n, spec.channel, spec.count};
        sp_cal_info_t info;
        memset(&info, 0, sizeof(info));
        info.nuclide = cal_nuc[i];
        info.activity = activity_of(anames, acts, nact, cal_nuc[i]);
        sp_request_t req;
        memset(&req, 0, sizeof(req));
        req.op = SP_OP_ADD;
        req.spectrum = &in;
        req.info = &info;
        sp_response_t rsp;
        sp_status_t st = sp_process(mods[0], &req, &rsp);
        printf("ADD %-8s 道数 %d  源强 %.1f  状态 %s\n",
               cal_nuc[i], spec.n, info.activity,
               st == SP_OK ? "OK" : rsp.message);
        sp_response_free(&rsp);
        if (st != SP_OK) return 1;
    }

    sp_request_t freq;
    memset(&freq, 0, sizeof(freq));
    freq.op = SP_OP_FINALIZE;
    sp_response_t frsp;
    sp_status_t st = sp_process(mods[0], &freq, &frsp);
    if (st != SP_OK) {
        printf("FINALIZE 失败：%s\n", frsp.message);
        return 1;
    }
    const sp_calibration_t *cal = frsp.calibration;
    printf("FINALIZE 样点 %d，能量刻度 E_fit = %.8f*E + %.6f，"
           "最大残差 %.4f keV\n",
           cal->n_points, cal->energy_coef[0], cal->energy_coef[1],
           cal->max_abs_residual_keV);
    printf("  效率多项式 %.6g %.6g %.6g %.6g，最大相对偏差 %.4f\n",
           cal->eff_poly[0], cal->eff_poly[1], cal->eff_poly[2],
           cal->eff_poly[3], cal->max_relative_deviation);
    check_matrix(cal);
    sp_response_free(&frsp);
    printf("刻度耗时 %.2f s\n", now_sec() - t0);

    struct { const char *sid; const char *app; } cases[3] = {
        {"mix_all", "calibration_basic"},
        {"mix_wide", "scene_mixed"},
        {"single_241Am", "calibration_basic"},
    };
    int failures = 0;
    for (int c = 0; c < 3; ++c) {
        input_spectrum_t spec;
        snprintf(path, sizeof(path), "%s/scene_%s.txt", dir, cases[c].sid);
        if (read_spectrum(path, &spec) != 0) {
            printf("读取 %s 失败\n", path);
            return 1;
        }
        sp_spectrum_t in = {spec.n, spec.channel, spec.count};
        sp_request_t dreq;
        memset(&dreq, 0, sizeof(dreq));
        dreq.op = SP_OP_RUN;
        dreq.spectrum = &in;
        sp_response_t drsp;
        double t1 = now_sec();
        st = sp_process(mods[1], &dreq, &drsp);
        if (st != SP_OK) {
            printf("反卷积 %s 失败：%s\n", cases[c].sid, drsp.message);
            return 1;
        }
        printf("反卷积 %-14s 峰 %d 个，耗时 %.2f s，首峰",
               cases[c].sid, drsp.peaks->n, now_sec() - t1);
        for (int i = 0; i < drsp.peaks->n && i < 5; ++i)
            printf(" %.2f", drsp.peaks->items[i].E_keV);
        printf(" keV\n");
        sp_response_free(&drsp);

        sp_request_t ireq;
        memset(&ireq, 0, sizeof(ireq));
        ireq.op = SP_OP_RUN;
        ireq.spectrum = &in;
        const char *apps[1] = {cases[c].app};
        ireq.applications = apps;
        ireq.n_applications = 1;
        sp_response_t irsp;
        t1 = now_sec();
        st = sp_process(mods[2], &ireq, &irsp);
        if (st != SP_OK) {
            printf("识别 %s 失败：%s\n", cases[c].sid, irsp.message);
            return 1;
        }
        printf("识别   %-14s 库 %d 列，峰 %d 个，耗时 %.2f s\n",
               cases[c].sid, irsp.nuclides->library_size,
               irsp.nuclides->n_peaks, now_sec() - t1);
        for (int i = 0; i < irsp.nuclides->n; ++i) {
            const sp_nuclide_t *u = &irsp.nuclides->items[i];
            printf("    %-8s 活度 %12.1f  强度 %12.1f  z %5.2f  P %.6f\n",
                   u->name, u->activity, u->strength_counts, u->z,
                   u->confidence);
        }
        char exp[64][SP_MAX_NAME];
        snprintf(path, sizeof(path), "%s/expected_%s.txt", dir, cases[c].sid);
        int ne = read_expected(path, exp);
        int miss = 0, extra = 0;
        for (int i = 0; i < ne; ++i)
            if (!found_contains(irsp.nuclides, exp[i])) ++miss;
        for (int i = 0; i < irsp.nuclides->n; ++i)
            if (!expect_contains(exp, ne, irsp.nuclides->items[i].name)) ++extra;
        printf("    对标 Python：期望 %d 个，实际 %d 个，漏报 %d，误报 %d，%s\n",
               ne, irsp.nuclides->n, miss, extra,
               extra == 0 && miss == 0 ? "一致" : "不一致");
        if (extra != 0 || miss != 0) ++failures;
        sp_response_free(&irsp);
    }

    for (int i = 0; i < 3; ++i) sp_module_free(mods[i]);
    sp_context_free(ctx);
    printf("%s\n", failures == 0 ? "端到端测试通过" : "端到端测试存在不一致");
    return failures == 0 ? 0 : 2;
}
