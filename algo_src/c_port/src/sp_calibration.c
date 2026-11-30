/* 刻度模块：ADD 逐个核素谱缓存峰拟合样点，FINALIZE 统一计算刻度与响应矩阵。 */

#include "sp_internal.h"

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
    int lib = info->nuclide ? find_lib_entry(info->nuclide) : -1;
    if (lib >= 0) {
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
    } else if (info->lines_keV && info->n_lines > 0) {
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
        sp_free(y);
        return sp_response_error(r, SP_ERR_INVALID_ARG,
                                 "需要核素名或显式能量线表");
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
    if (n < 4)
        return sp_response_error(r, SP_ERR_NO_DATA, "有效刻度样点少于 4 个");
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
        ga[i] = e;
        ya[i] = sp_fwhm(ctx, e) / sp_width_factor(nu, mm, 0.0);
    }
    st = sp_polyfit(ga, ya, P, 3, cal->shape_a);
    sp_free(ga); sp_free(ya);
    if (st != SP_OK) goto fail;

    int ng = 0;
    for (int i = 0; i < n; ++i)
        if (xe[i] > 40.0 && s->points[i].eps_hat > 0.0) ++ng;
    if (ng >= 2) {
        double *gl = (double *)sp_malloc((size_t)ng * sizeof(double));
        double *gy = (double *)sp_malloc((size_t)ng * sizeof(double));
        if (!gl || !gy) {
            sp_free(gl); sp_free(gy); st = SP_ERR_NO_MEMORY; goto fail;
        }
        int k = 0;
        for (int i = 0; i < n; ++i) {
            if (xe[i] <= 40.0 || s->points[i].eps_hat <= 0.0) continue;
            gl[k] = log(xe[i] / cal->eff_ref_keV);
            gy[k] = log(s->points[i].eps_hat);
            ++k;
        }
        st = sp_polyfit(gl, gy, ng, 3, cal->eff_poly);
        sp_free(gl); sp_free(gy);
        if (st != SP_OK) goto fail;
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
{
    if (!module || module->kind != SP_MODULE_CALIBRATION ||
        !module->state || !out || n_max <= 0) return 0;
    const sp_cal_state_t *s = (const sp_cal_state_t *)module->state;
    int n = s->n_last_fit;
    if (n > n_max) n = n_max;
    if (n > SP_MAX_CAL_FIT_POINTS) n = SP_MAX_CAL_FIT_POINTS;
    if (n > 0)
        memcpy(out, s->last_fit, (size_t)n * sizeof(sp_cal_fit_point_t));
    return n;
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
