/* sp_identify.c
 *
 * 核素识别模块。把输入谱重采样到等间隔能量轴，复用反卷积得到峰表，
 * 再按应用场景标签取库视图，构造期望面积矩阵 M，用带 L1 惩罚的 FISTA
 * 选候选核素、在子集上无惩罚重估并逐个剪枝，最后给出活度、强度与置信度。
 * 算法口径与 specpipe/identify.py 一致。
 */
#include "sp_internal.h"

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
