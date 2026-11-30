/* 通用数值工具、上下文、稀疏矩阵与核素库视图。 */

#include "sp_internal.h"
#include "sp_nuclides_data.h"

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
