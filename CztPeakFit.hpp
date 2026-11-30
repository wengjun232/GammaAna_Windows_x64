#ifndef CZT_PEAK_FIT_HPP
#define CZT_PEAK_FIT_HPP

// CZT 单能峰拟合核心，纯 C++17，无第三方依赖，不依赖 Qt。
//
// 峰形取自 Neuer & Jacobs, IEEE NSS/MIC 2015, 式 (1)：
//   S(xi) = (1 + xi^2)^(-m) * (1 - eps*arctan(xi)) * exp(-nu*arctan(xi))
//   xi    = (x - mu) / a
//   peak  = area * S / (a * N),  N = int S dxi
//   bkg   = bg0 + bg1*x + bg2*x^2
//
// 参数顺序固定为：
//   0 area, 1 mu, 2 a, 3 nu, 4 m, 5 bg0, 6 bg1, 7 bg2, 8 eps


#include <array>
#include <string>
#include <vector>
#include <iostream>
#include <cstring>
#include <cstdint>

namespace czt {

constexpr int kNParams = 9;
using Params = std::array<double, kNParams>;
using Covariance = std::array<Params, kNParams>;

// FitOptions::eps 取该值时表示 eps 作为自由参数参与拟合。
constexpr double kEpsFree = -1.0;

struct FitOptions {
    // 默认把 eps 固定为 0.05，只解 8 个自由参数；显式传入 kEpsFree 时才
    // 走两步法，把 eps 作为第 9 个自由参数参与拟合。
    double eps = 0.05;
    double epsBound = 0.05;      // 自由模式的上界，论文要求 0 < eps << 1
    double m0 = 4.0;             // 估读半高宽时假定的尾指数
    int maxIterations = 400;     // 每步 LM 的最大迭代数
    double smoothFrac = 0.02;    // 估读峰位时的平滑窗占比
    // 固定 eps 时用多组峰形初值各跑一次，按目标函数与触界数择优，
    // 避开估读半高宽失真时落入的局部极小。
    bool multiStart = true;
    // 单峰模型只在峰附近成立。拟合窗口超过该倍数的半高宽时自动收缩到
    // 以估读峰位为中心的一段数据；取 0 表示始终用完整输入窗口。
    double maxWindowFwhm = 8.0;
    // a 与 m 沿等值线退化，m 会不受约束地往上跑。以 m0 为中心的弱先验
    // 只抑制极端尾指数，取 0 可关闭；对残差已经很小的拟合影响可忽略。
    double mPriorWeight = 1.5;
};

struct FitResult {
    Params popt{};               // 拟合参数，9 元素
    Covariance pcov{};           // 协方差，9x9
    Params perr{};               // 参数标准差
    Params lower{};              // 使用的下界，供诊断
    Params upper{};              // 使用的上界，供诊断

    double chi2 = 0.0;
    double chi2Red = 0.0;
    int dof = 0;
    int npar = 9;
    int nPoints = 0;
    int iterations = 0;
    bool converged = false;
    double fitWindowLo = 0.0;    // 实际参与拟合的道址区间
    double fitWindowHi = 0.0;

    double area = 0.0, mu = 0.0, a = 0.0, nu = 0.0, m = 0.0, eps = 0.0;
    double fwhm = 0.0;
    double modelPeakChannel = 0.0;
    double dataPeakChannel = 0.0;
    double backgroundAtPeak = 0.0;
    double nuPlusEps = 0.0;
    double corrNuEps = 0.0;

    bool epsFree = false;
    bool epsDegenerate = false;  // nu 与 eps 完全相关，单谱只有 nu+eps 可测
    bool pcovReliable = true;    // 退化时整个 pcov 失真
    std::vector<std::string> atBound;
    std::string message;
};

struct ShapeEstimate {
    double mu0 = 0.0;            // 平滑后扣本底的峰值位置
    double h0 = 0.0;             // 峰位处净峰高
    double fwhm = 0.0;           // 半高宽，与 x 同单位
    double slope = 0.0;          // 两端直线本底的斜率
    double bgAtMu = 0.0;         // 该直线在 mu0 处的值
    double span = 0.0;           // 拟合窗口宽度
};

struct InitialGuess {
    Params p0{};
    Params lb{};
    Params ub{};
    double xRef = 0.0;           // 本底展开中心，等于 mu0
};

// 模型函数，供绘图与积分校验使用
double pearson4Norm(double nu, double m, double eps);
double peak(double x, double area, double mu, double a,
            double nu, double m, double eps);
double background(double x, double bg0, double bg1, double bg2);
double spectrum(double x, const Params& p);

double fwhmToA(double fwhm, double m);
double aToFwhm(double a, double m);

ShapeEstimate estimateShape(const std::vector<double>& x,
                            const std::vector<double>& y,
                            double smoothFrac = 0.02);
InitialGuess initialGuess(const std::vector<double>& x,
                          const std::vector<double>& y,
                          const FitOptions& opt = {});

// 主入口。x 与 y 等长，y 为逐道计数；内部按 sqrt(max(y,1)) 做泊松加权。
FitResult fitSpectrum(const std::vector<double>& x,
                      const std::vector<double>& y,
                      const FitOptions& opt = {});

// 生成三条曲线供 Qt 绘图，长度与 x 相同
void drawAll(const std::vector<double>& x, const Params& p,
             std::vector<double>& outBackground,
             std::vector<double>& outPeak,
             std::vector<double>& outTotal);

}  // namespace czt

// ---------------------------------------------------------------- 实现

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <sstream>

namespace czt {
namespace {

constexpr double kPi = 3.14159265358979323846264338327950288;
constexpr int kGlNodes = 200;

double clamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// ---------------------------------------------------------------- 小矩阵运算
using Vec = std::vector<double>;
using Mat = std::vector<Vec>;

Mat zeros(int r, int c) { return Mat(r, Vec(c, 0.0)); }

Mat identity(int n) {
    Mat m = zeros(n, n);
    for (int i = 0; i < n; ++i) m[i][i] = 1.0;
    return m;
}

Mat matmul(const Mat& a, const Mat& b) {
    const int r = static_cast<int>(a.size());
    const int k = static_cast<int>(b.size());
    const int c = k ? static_cast<int>(b[0].size()) : 0;
    Mat out = zeros(r, c);
    for (int i = 0; i < r; ++i)
        for (int j = 0; j < c; ++j) {
            double s = 0.0;
            for (int t = 0; t < k; ++t) s += a[i][t] * b[t][j];
            out[i][j] = s;
        }
    return out;
}

Mat transpose(const Mat& a) {
    const int r = static_cast<int>(a.size());
    const int c = r ? static_cast<int>(a[0].size()) : 0;
    Mat out = zeros(c, r);
    for (int i = 0; i < r; ++i)
        for (int j = 0; j < c; ++j) out[j][i] = a[i][j];
    return out;
}

Vec matvec(const Mat& a, const Vec& v) {
    Vec out(a.size(), 0.0);
    for (size_t i = 0; i < a.size(); ++i) {
        double s = 0.0;
        for (size_t j = 0; j < v.size(); ++j) s += a[i][j] * v[j];
        out[i] = s;
    }
    return out;
}

// 列主元高斯消元，解 A x = b
bool solveLinear(Mat a, Vec b, Vec& x) {
    const int n = static_cast<int>(b.size());
    x.assign(n, 0.0);
    for (int col = 0; col < n; ++col) {
        int piv = col;
        for (int r = col + 1; r < n; ++r)
            if (std::fabs(a[r][col]) > std::fabs(a[piv][col])) piv = r;
        if (std::fabs(a[piv][col]) < 1e-300) return false;
        if (piv != col) {
            std::swap(a[piv], a[col]);
            std::swap(b[piv], b[col]);
        }
        const double d = a[col][col];
        for (int r = col + 1; r < n; ++r) {
            const double f = a[r][col] / d;
            if (f == 0.0) continue;
            for (int c = col; c < n; ++c) a[r][c] -= f * a[col][c];
            b[r] -= f * b[col];
        }
    }
    for (int i = n - 1; i >= 0; --i) {
        double s = b[i];
        for (int j = i + 1; j < n; ++j) s -= a[i][j] * x[j];
        x[i] = s / a[i][i];
    }
    return true;
}

// Gauss-Jordan 求逆。输入应已按对角元归一化，否则各参数量级相差六个数量级时
// 统一的正则化项会淹没小对角元，把协方差压低。退化参数会得到很大的方差。
bool invertMatrix(Mat a, Mat& inv) {
    const int n = static_cast<int>(a.size());
    inv = identity(n);
    constexpr double reg = 1e-12;
    for (int i = 0; i < n; ++i) a[i][i] += reg;

    for (int col = 0; col < n; ++col) {
        int piv = col;
        for (int r = col + 1; r < n; ++r)
            if (std::fabs(a[r][col]) > std::fabs(a[piv][col])) piv = r;
        if (std::fabs(a[piv][col]) < 1e-300) return false;
        if (piv != col) {
            std::swap(a[piv], a[col]);
            std::swap(inv[piv], inv[col]);
        }
        const double d = a[col][col];
        for (int c = 0; c < n; ++c) {
            a[col][c] /= d;
            inv[col][c] /= d;
        }
        for (int r = 0; r < n; ++r) {
            if (r == col) continue;
            const double f = a[r][col];
            if (f == 0.0) continue;
            for (int c = 0; c < n; ++c) {
                a[r][c] -= f * a[col][c];
                inv[r][c] -= f * inv[col][c];
            }
        }
    }
    return true;
}

// -------------------------------------------------- Gauss-Legendre 节点与权重
struct GlRule {
    Vec phi, w, cosPhi;
};

const GlRule& glRule() {
    static const GlRule rule = [] {
        GlRule r;
        const int n = kGlNodes;
        Vec t(n, 0.0), w(n, 0.0);
        const int half = (n + 1) / 2;
        for (int i = 0; i < half; ++i) {
            double z = std::cos(kPi * (i + 0.75) / (n + 0.5));
            double pp = 0.0;
            for (int it = 0; it < 100; ++it) {
                double p1 = 1.0, p2 = 0.0;
                for (int j = 0; j < n; ++j) {
                    const double p3 = p2;
                    p2 = p1;
                    p1 = ((2.0 * j + 1.0) * z * p2 - j * p3) / (j + 1.0);
                }
                pp = n * (z * p1 - p2) / (z * z - 1.0);
                const double dz = p1 / pp;
                z -= dz;
                if (std::fabs(dz) < 1e-15) break;
            }
            t[i] = -z;
            t[n - 1 - i] = z;
            w[i] = 2.0 / ((1.0 - z * z) * pp * pp);
            w[n - 1 - i] = w[i];
        }
        r.phi.resize(n);
        r.w.resize(n);
        r.cosPhi.resize(n);
        for (int i = 0; i < n; ++i) {
            r.phi[i] = t[i] * kPi / 2.0;
            r.w[i] = w[i] * kPi / 2.0;
            r.cosPhi[i] = std::cos(r.phi[i]);
        }
        return r;
    }();
    return rule;
}

}  // namespace

// ------------------------------------------------------------------ 模型
inline double pearson4Norm(double nu, double m, double eps) {
    // xi = tan(phi) 换元后
    // N = int cos(phi)^(2m-2) (1 - eps*phi) exp(-nu*phi) dphi
    const GlRule& g = glRule();
    double s = 0.0;
    const double power = 2.0 * m - 2.0;
    for (int i = 0; i < kGlNodes; ++i) {
        s += g.w[i] * std::pow(g.cosPhi[i], power)
             * (1.0 - eps * g.phi[i]) * std::exp(-nu * g.phi[i]);
    }
    return s;
}

inline double peak(double x, double area, double mu, double a,
            double nu, double m, double eps) {
    const double xi = (x - mu) / a;
    const double shape = std::pow(1.0 + xi * xi, -m)
                         * (1.0 - eps * std::atan(xi))
                         * std::exp(-nu * std::atan(xi));
    return area * shape / (a * pearson4Norm(nu, m, eps));
}

inline double background(double x, double bg0, double bg1, double bg2) {
    return bg0 + bg1 * x + bg2 * x * x;
}

inline double spectrum(double x, const Params& p) {
    return peak(x, p[0], p[1], p[2], p[3], p[4], p[8])
           + background(x, p[5], p[6], p[7]);
}

inline double fwhmToA(double fwhm, double m) {
    return fwhm / (2.0 * std::sqrt(std::pow(2.0, 1.0 / m) - 1.0));
}

inline double aToFwhm(double a, double m) {
    return 2.0 * a * std::sqrt(std::pow(2.0, 1.0 / m) - 1.0);
}

// ------------------------------------------------------ 形状估读与初值边界
inline ShapeEstimate estimateShape(const std::vector<double>& x,
                            const std::vector<double>& y,
                            double smoothFrac) {
    ShapeEstimate e;
    const int n = static_cast<int>(std::min(x.size(), y.size()));
    if (n < 5) return e;

    int k = static_cast<int>(std::lround(n * smoothFrac));
    k = (k / 2) * 2 + 1;
    k = std::max(3, k);
    const int half = k / 2;

    Vec ys(n, 0.0);
    for (int i = 0; i < n; ++i) {
        double s = 0.0;
        for (int t = 0; t < k; ++t) {
            int idx = i + t - half;
            idx = std::clamp(idx, 0, n - 1);
            s += y[idx];
        }
        ys[i] = s / k;
    }

    const int ne = std::max(5, n / 10);
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0, cnt = 0.0;
    auto addPoint = [&](int i) {
        sx += x[i];
        sy += y[i];
        sxx += x[i] * x[i];
        sxy += x[i] * y[i];
        cnt += 1.0;
    };
    for (int i = 0; i < ne; ++i) addPoint(i);
    for (int i = n - ne; i < n; ++i) addPoint(i);

    const double den = cnt * sxx - sx * sx;
    const double slope = std::fabs(den) > 1e-300 ? (cnt * sxy - sx * sy) / den : 0.0;
    const double icpt = (sy - slope * sx) / cnt;

    Vec base(n);
    for (int i = 0; i < n; ++i) base[i] = slope * x[i] + icpt;
    int i0 = 0;
    double best = -std::numeric_limits<double>::max();
    for (int i = 0; i < n; ++i) {
        const double v = ys[i] - base[i];
        if (v > best) { best = v; i0 = i; }
    }
    e.mu0 = x[i0];
    e.h0 = std::max(ys[i0] - base[i0], 1.0);

    int i = i0, j = i0;
    while (i > 0 && (ys[i] - base[i]) > e.h0 / 2.0) --i;
    while (j < n - 1 && (ys[j] - base[j]) > e.h0 / 2.0) ++j;
    e.fwhm = x[j] - x[i];
    e.span = x[n - 1] - x[0];
    if (!(e.fwhm > 0.0 && e.fwhm < 0.8 * e.span)) e.fwhm = 0.15 * e.span;
    e.slope = slope;
    e.bgAtMu = slope * e.mu0 + icpt;
    return e;
}

inline InitialGuess initialGuess(const std::vector<double>& x,
                          const std::vector<double>& y,
                          const FitOptions& opt) {
    InitialGuess g;
    if (x.empty() || y.empty()) return g;
    const ShapeEstimate e = estimateShape(x, y, opt.smoothFrac);
    const double left = x.front(), right = x.back();
    const double span = std::max(e.span, 1.0);
    const double a0 = std::max(fwhmToA(e.fwhm, opt.m0), 0.5);
    const double area0 = std::max(1.1 * e.h0 * e.fwhm, 1.0);
    const double epsBound = clamp(opt.epsBound, 1e-6, 0.99 * 2.0 / kPi);

    // 边界按窗口内计数的动态范围给余量，不再由一次半高宽估读锁死。
    // 峰心允许略出选区，避免框选切掉半个峰时把 mu 顶在端点上。
    const auto mm = std::minmax_element(y.begin(), y.end());
    const double yHi = std::max(*mm.second, e.h0);
    const double yRange = std::max(yHi - *mm.first, e.h0);
    const double c1Lim = 8.0 * yRange / span + 4.0 * std::fabs(e.slope) + 1e-3;
    const double c2Lim = 24.0 * yRange / (span * span) + 1e-6;
    const double c0Hi = 4.0 * (yHi + 1.0);
    const double aLo = std::max(0.10 * a0, 0.2);
    const double aHi = std::max(std::min(10.0 * a0, 2.0 * span), 2.0 * aLo);
    const double muRadius = std::max(3.0 * e.fwhm, 0.15 * span);

    g.p0 = {area0, e.mu0, a0, 0.0, opt.m0,
            e.bgAtMu, e.slope, 0.0, 0.0};
    g.lb = {0.0,
            std::max(left - 0.05 * span, e.mu0 - muRadius),
            aLo, -12.0, 0.75, 0.0, -c1Lim, -c2Lim, 0.0};
    g.ub = {20.0 * area0,
            std::min(right + 0.05 * span, e.mu0 + muRadius),
            aHi, 12.0, 20.0, c0Hi, c1Lim, c2Lim, epsBound};
    g.xRef = e.mu0;

    for (int j = 0; j < kNParams; ++j) {
        const double d = g.ub[j] - g.lb[j];
        g.p0[j] = clamp(g.p0[j], g.lb[j] + 1e-9 * d, g.ub[j] - 1e-9 * d);
    }
    return g;
}

namespace {

// ------------------------------------------------------------------ 优化问题
// 残差与雅可比共用同一套模型计算。归一化积分 N 只依赖形状参数，每条谱算一次；
// 逐道重复计算既慢，又容易在两个分支里写出不一致的峰形。
struct Problem {
    const Vec* x = nullptr;
    const Vec* y = nullptr;
    Vec sigma;
    double xRef = 0.0;
    double epsFixed = kEpsFree;
    double mPrior = 4.0;          // 尾指数弱先验中心
    double mPriorWeight = 0.0;    // 0 表示不加先验

    int npar() const { return epsFixed == kEpsFree ? 9 : 8; }
    bool hasPrior() const { return mPriorWeight > 0.0; }

    void computeModel(const double* p, Vec& out) const {
        const size_t n = x->size();
        out.resize(n);
        const double e = (epsFixed == kEpsFree) ? p[8] : epsFixed;
        const double area = p[0], mu = p[1], a = p[2];
        const double nu = p[3], m = p[4];
        const double c0 = p[5], c1 = p[6], c2 = p[7];
        const double norm = std::max(pearson4Norm(nu, m, e), 1e-300);
        const double scale = area / (a * norm);
        const double* xd = x->data();
        for (size_t i = 0; i < n; ++i) {
            const double z = (xd[i] - mu) / a;
            const double at = std::atan(z);
            const double shape = std::exp(-m * std::log1p(z * z) - nu * at)
                                 * (1.0 - e * at);
            const double u = xd[i] - xRef;
            out[i] = scale * shape + c0 + c1 * u + c2 * u * u;
        }
    }

    void computeResiduals(const double* p, Vec& out) const {
        Vec model;
        computeModel(p, model);
        const size_t n = x->size();
        out.resize(n + (hasPrior() ? 1 : 0));
        for (size_t i = 0; i < n; ++i)
            out[i] = (model[i] - (*y)[i]) / sigma[i];
        if (hasPrior())
            out[n] = mPriorWeight * std::log(std::max(p[4], 1e-6) / mPrior);
    }
};

struct LmOutput {
    Vec p;
    Mat jac;          // 加权雅可比，n x npar，p 空间
    double chi2 = 0.0;
    int iterations = 0;
    bool converged = false;
};

Vec residuals(const Problem& pr, const Vec& p) {
    Vec r;
    pr.computeResiduals(p.data(), r);
    return r;
}

double chiSquared(const Vec& r) {
    double s = 0.0;
    for (double v : r) s += v * v;
    return s;
}

// 中心差分雅可比，扰动点裁剪在边界内，边界上自动退化为单侧差分。
// 与残差共用 computeModel，梯度与模型严格一致。
Mat jacobian(const Problem& pr, const Vec& p, const Vec& lb,
             const Vec& ub, const Vec& step) {
    const int n = static_cast<int>(pr.x->size());
    const int k = static_cast<int>(p.size());
    const int rows = n + (pr.hasPrior() ? 1 : 0);
    Mat J = zeros(rows, k);
    Vec pa = p, pb = p;
    Vec fa(n, 0.0), fb(n, 0.0);
    for (int j = 0; j < k; ++j) {
        const double hi = std::min(p[j] + step[j], ub[j]);
        const double lo = std::max(p[j] - step[j], lb[j]);
        const double dh = hi - lo;
        if (dh <= 0.0) continue;
        pa[j] = hi;
        pb[j] = lo;
        pr.computeModel(pa.data(), fa);
        pr.computeModel(pb.data(), fb);
        for (int i = 0; i < n; ++i)
            J[i][j] = (fa[i] - fb[i]) / dh / pr.sigma[i];
        if (j == 4 && pr.hasPrior())
            J[n][4] = pr.mPriorWeight
                      * (std::log(std::max(hi, 1e-6))
                         - std::log(std::max(lo, 1e-6))) / dh;
        pa[j] = p[j];
        pb[j] = p[j];
    }
    return J;
}

LmOutput solveLM(const Problem& pr, Vec p, const Vec& lb, const Vec& ub,
                 const Vec& scale, int maxIter) {
    LmOutput out;
    const int k = static_cast<int>(p.size());
    Vec step(k);
    for (int j = 0; j < k; ++j)
        step[j] = 1e-5 * std::max(std::fabs(p[j]), scale[j]);

    Vec r = residuals(pr, p);
    double chi2 = chiSquared(r);
    double lambda = 1e-3;
    int smallSteps = 0;

    for (int it = 0; it < maxIter; ++it) {
        const Mat J = jacobian(pr, p, lb, ub, step);

        // 在缩放参数 q_j = p_j / s_j 下构造法方程
        Mat H = zeros(k, k);
        Vec g(k, 0.0);
        for (int i = 0; i < static_cast<int>(J.size()); ++i) {
            for (int j = 0; j < k; ++j) {
                const double jq = J[i][j] * scale[j];
                g[j] += jq * r[i];
                for (int l = 0; l < k; ++l)
                    H[j][l] += jq * J[i][l] * scale[l];
            }
        }
        // 参数贴界且下降方向仍指向界外时把该自由度冻结。硬投影 LM 不处理
        // 活跃约束的话，投影梯度始终不为零，会一直撞墙直到跑满迭代上限。
        std::vector<char> frozen(k, 0);
        for (int j = 0; j < k; ++j) {
            const double band = 1e-9 * (ub[j] - lb[j]);
            if (p[j] <= lb[j] + band && g[j] > 0.0) frozen[j] = 1;
            if (p[j] >= ub[j] - band && g[j] < 0.0) frozen[j] = 1;
        }

        double maxDiag = 0.0;
        for (int j = 0; j < k; ++j) maxDiag = std::max(maxDiag, H[j][j]);
        Mat A = H;
        for (int j = 0; j < k; ++j) A[j][j] += lambda * std::max(H[j][j], maxDiag * 1e-12);
        for (int j = 0; j < k; ++j) {
            if (!frozen[j]) continue;
            for (int l = 0; l < k; ++l) { A[j][l] = 0.0; A[l][j] = 0.0; }
            A[j][j] = 1.0;
        }

        Vec rhs(k);
        for (int j = 0; j < k; ++j) rhs[j] = frozen[j] ? 0.0 : -g[j];
        Vec dq;
        if (!solveLinear(A, rhs, dq)) break;

        Vec dp(k), trial(k);
        double maxdq = 0.0, gtol = 0.0;
        for (int j = 0; j < k; ++j) {
            dp[j] = scale[j] * dq[j];
            if (!frozen[j]) {
                maxdq = std::max(maxdq, std::fabs(dq[j]));
                gtol = std::max(gtol, std::fabs(g[j]));
            }
            const double tol = 1e-12 * (ub[j] - lb[j]);
            trial[j] = clamp(p[j] + dp[j], lb[j] + tol, ub[j] - tol);
        }

        const Vec rTrial = residuals(pr, trial);
        const double chi2Trial = chiSquared(rTrial);

        if (chi2Trial < chi2) {
            const double gain = chi2 - chi2Trial;
            p = trial;
            r = rTrial;
            chi2 = chi2Trial;
            for (int j = 0; j < k; ++j)
                step[j] = 1e-5 * std::max(std::fabs(p[j]), scale[j]);
            lambda = std::max(lambda / 3.0, 1e-12);
            const bool tiny = gain < 1e-8 * std::max(chi2, 1.0)
                              || maxdq < 1e-9 || gtol < 1e-8;
            if (tiny && it >= 5) {
                if (++smallSteps >= 3) {
                    out.converged = true;
                    out.iterations = it + 1;
                    break;
                }
            } else {
                smallSteps = 0;
            }
        } else {
            lambda = std::min(lambda * 8.0, 1e12);
            smallSteps = 0;
            if (lambda >= 1e12 && maxdq < 1e-8) {
                out.converged = true;
                out.iterations = it + 1;
                break;
            }
        }
        out.iterations = it + 1;
    }

    out.p = p;
    out.jac = jacobian(pr, p, lb, ub, step);
    out.chi2 = chiSquared(residuals(pr, p));
    return out;
}

// 由加权雅可比求参数协方差，absolute_sigma 语义下不额外缩放。
// 先按 sqrt(H_jj) 做对角预条件，把信息矩阵条件数压下来再求逆。
Mat covariance(const Mat& J) {
    const int k = static_cast<int>(J[0].size());
    Mat H = zeros(k, k);
    for (const Vec& row : J)
        for (int j = 0; j < k; ++j)
            for (int l = 0; l < k; ++l) H[j][l] += row[j] * row[l];

    Vec d(k, 1.0);
    for (int j = 0; j < k; ++j)
        d[j] = std::sqrt(std::max(H[j][j], 1e-300));
    Mat Hq = zeros(k, k);
    for (int j = 0; j < k; ++j)
        for (int l = 0; l < k; ++l) Hq[j][l] = H[j][l] / (d[j] * d[l]);

    Mat covq;
    if (!invertMatrix(Hq, covq)) return zeros(k, k);
    Mat inv = zeros(k, k);
    for (int j = 0; j < k; ++j)
        for (int l = 0; l < k; ++l) inv[j][l] = covq[j][l] / (d[j] * d[l]);
    // 对称化，压掉求逆的舍入不对称
    for (int j = 0; j < k; ++j)
        for (int l = j + 1; l < k; ++l) {
            const double v = 0.5 * (inv[j][l] + inv[l][j]);
            inv[j][l] = inv[l][j] = v;
        }
    return inv;
}

// 中心化本底系数 c 换算成原始 x 的系数 b：
//   b0 = c0 - c1*x0 + c2*x0^2, b1 = c1 - 2*c2*x0, b2 = c2
Mat frameJacobian(int n, double x0) {
    Mat J = identity(n);
    J[5][5] = 1.0; J[5][6] = -x0; J[5][7] = x0 * x0;
    J[6][6] = 1.0; J[6][7] = -2.0 * x0;
    J[7][7] = 1.0;
    return J;
}

// 一组初值对应的完整拟合结果，放在匿名命名空间里以免局部类型携带外部链接。
struct FitCandidate {
    LmOutput final;
    Vec pFit, lbFit, ubFit, lb9, ub9;
    int npar = 8;
    int iterations = 0;
    int boundCount = 0;
    bool converged = false;
    bool flatDirection = false;
};

FitCandidate runFitCandidate(Problem& pr, const Vec& xv, const Vec& yv,
                             const ShapeEstimate& se, const FitOptions& opt,
                             bool freeEps, double m0, bool twoStep,
                             double epsFinal) {
    FitOptions guessOpt = opt;
    guessOpt.m0 = m0;
    const InitialGuess ig = initialGuess(xv, yv, guessOpt);
    Vec lb9(ig.lb.begin(), ig.lb.end());
    Vec ub9(ig.ub.begin(), ig.ub.end());
    Vec p09(ig.p0.begin(), ig.p0.end());
    const double span = std::max(se.span, 1.0);
    Vec scale9 = {std::max(p09[0], 1.0), std::max(se.fwhm, 1.0),
                  std::max(p09[2], 1.0), 1.0, 1.0,
                  std::max(se.h0, 1.0),
                  std::max(2.0 * se.h0 / span, 1e-3),
                  std::max(4.0 * se.h0 / (span * span), 1e-5),
                  std::max(ub9[8], 1e-3)};
    const Vec lb8(lb9.begin(), lb9.begin() + 8);
    const Vec ub8(ub9.begin(), ub9.begin() + 8);
    const Vec scale8(scale9.begin(), scale9.begin() + 8);
    const Vec p08(p09.begin(), p09.begin() + 8);

    FitCandidate c;
    c.lb9 = lb9;
    c.ub9 = ub9;
    pr.xRef = ig.xRef;

    if (twoStep) {
        pr.epsFixed = 0.0;
        const LmOutput first = solveLM(pr, p08, lb8, ub8, scale8,
                                       opt.maxIterations);
        c.iterations = first.iterations;
        if (freeEps) {
            pr.epsFixed = kEpsFree;
            Vec p9 = first.p;
            p9.push_back(std::min(0.5 * ub9[8], 1e-3));
            p9[8] = clamp(p9[8], lb9[8] + 1e-12, ub9[8] - 1e-12);
            c.final = solveLM(pr, p9, lb9, ub9, scale9, opt.maxIterations);
            c.pFit = c.final.p;
            c.lbFit = lb9; c.ubFit = ub9; c.npar = 9;
            c.iterations += c.final.iterations;
            // nu 与 eps 构成退化方向，参数会沿等值线缓慢滑动；目标函数不再
            // 下降时按已收敛处理。
            c.flatDirection = std::fabs(c.final.chi2 - first.chi2)
                <= 1e-4 * std::max(first.chi2, 1.0);
            c.converged = first.converged
                && (c.final.converged || c.flatDirection);
        } else {
            pr.epsFixed = epsFinal;
            c.final = solveLM(pr, first.p, lb8, ub8, scale8,
                              opt.maxIterations);
            c.pFit = c.final.p;
            c.lbFit = lb8; c.ubFit = ub8; c.npar = 8;
            c.iterations += c.final.iterations;
            c.converged = first.converged && c.final.converged;
        }
    } else {
        pr.epsFixed = epsFinal;
        c.final = solveLM(pr, p08, lb8, ub8, scale8, opt.maxIterations);
        c.pFit = c.final.p;
        c.lbFit = lb8; c.ubFit = ub8; c.npar = 8;
        c.iterations = c.final.iterations;
        c.converged = c.final.converged;
    }

    for (int j = 0; j < c.npar; ++j) {
        const double tol = 1e-6 * std::max(c.ubFit[j] - c.lbFit[j], 1e-12);
        if (c.pFit[j] - c.lbFit[j] < tol || c.ubFit[j] - c.pFit[j] < tol)
            ++c.boundCount;
    }
    return c;
}

}  // namespace

// ------------------------------------------------------------------ 主入口
inline FitResult fitSpectrum(const std::vector<double>& x,
                      const std::vector<double>& y,
                      const FitOptions& opt) {
    FitResult res;
    const int nAll = static_cast<int>(std::min(x.size(), y.size()));
    res.nPoints = nAll;
    if (nAll < kNParams + 2) {
        res.message = "数据点太少，无法拟合";
        return res;
    }

    // 单峰模型只在峰附近成立。窗口远宽于半高宽时把参与拟合的数据收缩到
    // 估读峰位两侧，避免用一条峰形去吸收整段谱里的其它峰与本底起伏。
    // 返回参数仍以输入道址为坐标，调用方按原窗口绘图即可。
    const Vec xAll(x.begin(), x.begin() + nAll);
    const Vec yAll(y.begin(), y.begin() + nAll);
    const ShapeEstimate seFull = estimateShape(xAll, yAll, opt.smoothFrac);
    int i0 = 0, i1 = nAll - 1;
    if (opt.maxWindowFwhm > 0.0 && seFull.fwhm > 0.0) {
        const double half = 0.5 * std::max(opt.maxWindowFwhm * seFull.fwhm,
                                           12.0);
        if (xAll[i1] - xAll[i0] > 2.0 * half) {
            const double lo = seFull.mu0 - half;
            const double hi = seFull.mu0 + half;
            while (i0 < i1 && xAll[i0] < lo) ++i0;
            while (i1 > i0 && xAll[i1] > hi) --i1;
            if (i1 - i0 + 1 < kNParams + 2) {
                int mid = static_cast<int>(std::lower_bound(
                    xAll.begin() + i0, xAll.begin() + i1 + 1, seFull.mu0)
                    - xAll.begin());
                mid = std::clamp(mid, i0, i1);
                i0 = std::max(0, mid - (kNParams + 2) / 2);
                i1 = std::min(nAll - 1, i0 + kNParams + 1);
                i0 = std::max(0, i1 - (kNParams + 1));
            }
        }
    }
    const int n = i1 - i0 + 1;
    const Vec xv(xAll.begin() + i0, xAll.begin() + i1 + 1);
    const Vec yv(yAll.begin() + i0, yAll.begin() + i1 + 1);
    res.nPoints = n;
    res.fitWindowLo = xv.front();
    res.fitWindowHi = xv.back();
    const ShapeEstimate se = estimateShape(xv, yv, opt.smoothFrac);

    Problem pr;
    pr.x = &xv;
    pr.y = &yv;
    pr.xRef = se.mu0;
    pr.mPrior = std::max(opt.m0, 0.5);
    pr.mPriorWeight = opt.mPriorWeight;
    pr.sigma.resize(n);
    for (int i = 0; i < n; ++i)
        pr.sigma[i] = std::sqrt(std::max(yv[i], 1.0));

    const bool freeEps = opt.eps == kEpsFree;
    const double epsValue = freeEps ? 0.0 : clamp(opt.eps, 0.0, 2.0 / kPi * 0.99);

    // 固定 eps 时另取两组峰形初值各跑一次，按目标函数择优；目标函数相近时
    // 取触界参数更少的解。
    std::vector<FitCandidate> cand;
    if (freeEps) {
        cand.push_back(runFitCandidate(pr, xv, yv, se, opt, true,
                                       opt.m0, true, kEpsFree));
    } else {
        cand.push_back(runFitCandidate(pr, xv, yv, se, opt, false,
                                       opt.m0, true, epsValue));
        if (opt.multiStart) {
            cand.push_back(runFitCandidate(pr, xv, yv, se, opt, false,
                                           2.0, false, epsValue));
            cand.push_back(runFitCandidate(pr, xv, yv, se, opt, false,
                                           8.0, false, epsValue));
        }
    }
    int bestIdx = 0;
    for (int i = 1; i < static_cast<int>(cand.size()); ++i) {
        const double relTol = 1e-3 * std::max(cand[bestIdx].final.chi2, 1.0);
        const double d = cand[bestIdx].final.chi2 - cand[i].final.chi2;
        if (d > relTol || (std::fabs(d) <= relTol
                           && cand[i].boundCount < cand[bestIdx].boundCount))
            bestIdx = i;
    }
    const FitCandidate& ch = cand[bestIdx];

    // 本底坐标系变换并补齐到 9 元素
    const Mat Jf = frameJacobian(ch.npar, se.mu0);
    const Vec pRaw = matvec(Jf, ch.pFit);
    const Mat covFit = covariance(ch.final.jac);
    const Mat covRaw = matmul(matmul(Jf, covFit), transpose(Jf));

    for (int j = 0; j < 8; ++j) {
        res.popt[j] = pRaw[j];
        for (int l = 0; l < 8; ++l) res.pcov[j][l] = covRaw[j][l];
    }
    res.popt[8] = freeEps ? ch.pFit[8] : epsValue;
    if (ch.npar == 9) {
        for (int j = 0; j < 9; ++j) {
            res.pcov[j][8] = covRaw[j][8];
            res.pcov[8][j] = covRaw[8][j];
        }
    }
    res.npar = ch.npar;
    res.epsFree = freeEps;
    res.iterations = ch.iterations;
    res.converged = ch.converged;
    res.chi2 = ch.final.chi2;
    res.dof = n - ch.npar;
    res.chi2Red = res.dof > 0 ? res.chi2 / res.dof : 0.0;
    for (int j = 0; j < kNParams; ++j) {
        res.lower[j] = ch.lb9[j];
        res.upper[j] = ch.ub9[j];
        res.perr[j] = std::sqrt(std::fabs(res.pcov[j][j]));
    }

    res.area = res.popt[0];
    res.mu = res.popt[1];
    res.a = res.popt[2];
    res.nu = res.popt[3];
    res.m = res.popt[4];
    res.eps = res.popt[8];
    res.fwhm = aToFwhm(res.a, res.m);
    res.nuPlusEps = res.nu + res.eps;

    const int iDataPeak = static_cast<int>(std::max_element(yv.begin(), yv.end()) - yv.begin());
    res.dataPeakChannel = xv[iDataPeak];
    res.backgroundAtPeak = background(res.dataPeakChannel,
                                      res.popt[5], res.popt[6], res.popt[7]);
    double peakBest = -std::numeric_limits<double>::max();
    const int grid = 20001;
    for (int i = 0; i < grid; ++i) {
        const double xx = xv.front() + (xv.back() - xv.front()) * i / (grid - 1.0);
        const double v = peak(xx, res.area, res.mu, res.a, res.nu, res.m, res.eps);
        if (v > peakBest) { peakBest = v; res.modelPeakChannel = xx; }
    }

    const double den = res.pcov[3][3] * res.pcov[8][8];
    res.corrNuEps = den > 0.0 ? res.pcov[3][8] / std::sqrt(den)
                              : std::numeric_limits<double>::quiet_NaN();
    res.epsDegenerate = freeEps && std::isfinite(res.corrNuEps)
                        && std::fabs(res.corrNuEps) > 0.999;
    res.pcovReliable = !res.epsDegenerate;

    static const char* names[9] = {"area", "mu", "a", "nu", "m",
                                   "c0", "c1", "c2", "eps"};
    for (int j = 0; j < ch.npar; ++j) {
        const double tol = 1e-6 * std::max(ch.ubFit[j] - ch.lbFit[j], 1e-12);
        if (ch.pFit[j] - ch.lbFit[j] < tol || ch.ubFit[j] - ch.pFit[j] < tol)
            res.atBound.emplace_back(names[j]);
    }
    std::ostringstream msg;
    msg << (res.converged ? "收敛" : "达到迭代上限") << ", " << res.iterations
        << " 次迭代";
    if (ch.flatDirection) msg << "; 目标函数已收敛, 参数沿退化方向漂移";
    if (!res.pcovReliable)
        msg << "; nu 与 eps 退化, 协方差不可用, 建议用 FitOptions::eps 固定 eps";
    if (!res.atBound.empty()) {
        msg << "; 触界参数 ";
        for (size_t i = 0; i < res.atBound.size(); ++i)
            msg << (i ? "," : "") << res.atBound[i];
    }
    if (res.chi2Red > 5.0)
        msg << "; 残差偏大, 选区内可能含多个峰或本底起伏";
    res.message = msg.str();
    return res;
}

inline void drawAll(const std::vector<double>& x, const Params& p,
             std::vector<double>& outBackground,
             std::vector<double>& outPeak,
             std::vector<double>& outTotal) {
    outBackground.resize(x.size());
    outPeak.resize(x.size());
    outTotal.resize(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        outPeak[i] = peak(x[i], p[0], p[1], p[2], p[3], p[4], p[8]);
        outBackground[i] = background(x[i], p[5], p[6], p[7]);
        outTotal[i] = outPeak[i] + outBackground[i];
    }
}

}  // namespace czt

#endif  // CZT_PEAK_FIT_HPP
