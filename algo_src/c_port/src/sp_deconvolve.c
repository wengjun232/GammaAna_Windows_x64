/* sp_deconvolve.c
 *
 * 反卷积模块。先用 Shepp-Vardi MLEM 迭代求解释卷积谱 phi，再在局部窗口内
 * 用响应矩阵列做加权最小二乘，给出峰位、峰面积与不确定度。算法口径与
 * specpipe/deconvolve.py 一致：平滑宽度、峰间距、窗口都以道或 keV 为单位。
 */
#include "sp_internal.h"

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
