/* 纯 C 接入模板。库本身不依赖 Qt，本文件给出后端程序从采集帧到识别结果的
   调用顺序。read_frame 在实际系统里换成采集回调即可，其余代码不必改动。 */

#include "specpipe.h"
#include <stdio.h>
#include <string.h>

#define MAX_N 6000

typedef struct frame {
    int32_t channel[MAX_N];
    double count[MAX_N];
    int n;
} frame_t;

static int read_frame(const char *path, frame_t *out)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    out->n = 0;
    while (out->n < MAX_N &&
           fscanf(f, "%d %lf", &out->channel[out->n],
                  &out->count[out->n]) == 2)
        ++out->n;
    fclose(f);
    return out->n > 0 ? 0 : -1;
}

static double read_activity(const char *path, const char *nuclide)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0.0;
    char name[SP_MAX_NAME];
    double act = 0.0;
    while (fscanf(f, "%31s %lf", name, &act) == 2)
        if (strcmp(name, nuclide) == 0) { fclose(f); return act; }
    fclose(f);
    return 0.0;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "tests/data";
    char path[1024];
    int rc = 1;

    sp_config_t cfg;
    sp_config_default(&cfg);
    sp_context_t *ctx = NULL;
    sp_module_t *cal = NULL, *dec = NULL, *id = NULL;
    if (sp_context_create(&ctx, &cfg) != SP_OK
        || sp_create_calibration(ctx, &cal) != SP_OK
        || sp_create_deconvolution(ctx, &dec) != SP_OK
        || sp_create_identification(ctx, &id) != SP_OK) {
        fprintf(stderr, "上下文或模块创建失败\n");
        goto cleanup;
    }

    /* 每个刻度核素各送一次 ADD，库内部只缓存拟合样点。 */
    const char *nuclides[4] = {"241Am", "57Co", "137Cs", "60Co"};
    for (int i = 0; i < 4; ++i) {
        frame_t frame;
        snprintf(path, sizeof(path), "%s/cal_%s.txt", dir, nuclides[i]);
        if (read_frame(path, &frame) != 0) {
            fprintf(stderr, "读取刻度谱失败 %s\n", nuclides[i]);
            goto cleanup;
        }
        snprintf(path, sizeof(path), "%s/activity.txt", dir);
        sp_spectrum_t spectrum = {frame.n, frame.channel, frame.count};
        sp_cal_info_t info;
        memset(&info, 0, sizeof(info));
        info.nuclide = nuclides[i];
        info.activity = read_activity(path, nuclides[i]);
        sp_request_t req;
        memset(&req, 0, sizeof(req));
        req.op = SP_OP_ADD;
        req.spectrum = &spectrum;
        req.info = &info;
        sp_response_t rsp;
        sp_status_t st = sp_process(cal, &req, &rsp);
        if (st != SP_OK) fprintf(stderr, "ADD 失败 %s\n", rsp.message);
        sp_response_free(&rsp);
        if (st != SP_OK) goto cleanup;
    }

    /* 刻度谱送齐后统一 FINALIZE，响应矩阵写入上下文供后续模块共用。 */
    sp_request_t freq;
    memset(&freq, 0, sizeof(freq));
    freq.op = SP_OP_FINALIZE;
    sp_response_t frsp;
    sp_status_t st = sp_process(cal, &freq, &frsp);
    if (st != SP_OK) {
        fprintf(stderr, "刻度失败 %s\n", frsp.message);
        sp_response_free(&frsp);
        goto cleanup;
    }
    printf("刻度样点 %d，矩阵 %d x %d，非零元 %zu\n",
           frsp.calibration->n_points,
           frsp.calibration->response->rows,
           frsp.calibration->response->cols,
           frsp.calibration->response->nnz);
    sp_response_free(&frsp);

    frame_t scene;
    snprintf(path, sizeof(path), "%s/scene_mix_all.txt", dir);
    if (read_frame(path, &scene) != 0) {
        fprintf(stderr, "读取场景谱失败\n");
        goto cleanup;
    }
    sp_spectrum_t spectrum = {scene.n, scene.channel, scene.count};

    sp_request_t dreq;
    memset(&dreq, 0, sizeof(dreq));
    dreq.op = SP_OP_RUN;
    dreq.spectrum = &spectrum;
    sp_response_t drsp;
    st = sp_process(dec, &dreq, &drsp);
    if (st != SP_OK) {
        fprintf(stderr, "反卷积失败 %s\n", drsp.message);
        sp_response_free(&drsp);
        goto cleanup;
    }
    printf("反卷积峰数 %d\n", drsp.peaks->n);
    sp_response_free(&drsp);

    const char *apps[1] = {"calibration_basic"};
    sp_request_t ireq;
    memset(&ireq, 0, sizeof(ireq));
    ireq.op = SP_OP_RUN;
    ireq.spectrum = &spectrum;
    ireq.applications = apps;
    ireq.n_applications = 1;
    sp_response_t irsp;
    st = sp_process(id, &ireq, &irsp);
    if (st != SP_OK) {
        fprintf(stderr, "识别失败 %s\n", irsp.message);
        sp_response_free(&irsp);
        goto cleanup;
    }
    printf("识别核素 %d 个\n", irsp.nuclides->n);
    for (int i = 0; i < irsp.nuclides->n; ++i) {
        const sp_nuclide_t *u = &irsp.nuclides->items[i];
        printf("  %-8s 强度 %12.1f  z %5.2f  置信度 %.6f\n",
               u->name, u->strength_counts, u->z, u->confidence);
    }
    sp_response_free(&irsp);
    rc = 0;

cleanup:
    sp_module_free(cal);
    sp_module_free(dec);
    sp_module_free(id);
    sp_context_free(ctx);
    return rc;
}
