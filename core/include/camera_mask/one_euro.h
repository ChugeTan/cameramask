// One Euro 时序滤波（与 windows_viewer/tracker.py::OneEuro 语义一致）。
#pragma once

#include <cmath>

namespace camera_mask {

class OneEuroFilter {
 public:
  OneEuroFilter(float min_cutoff = 1.2f, float beta = 0.02f, float d_cutoff = 1.0f)
      : min_cutoff_(static_cast<double>(min_cutoff)),
        beta_(static_cast<double>(beta)),
        d_cutoff_(static_cast<double>(d_cutoff)) {}

  void setParams(float min_cutoff, float beta, float d_cutoff) {
    min_cutoff_ = static_cast<double>(min_cutoff);
    beta_ = static_cast<double>(beta);
    d_cutoff_ = static_cast<double>(d_cutoff);
  }

  void reset() {
    has_prev_ = false;
    x_prev_ = 0.0;
    dx_prev_ = 0.0;
    t_prev_ = 0.0;
  }

  bool initialized() const { return has_prev_; }

  double operator()(double x, double t) {
    if (!has_prev_) {
      has_prev_ = true;
      x_prev_ = x;
      dx_prev_ = 0.0;
      t_prev_ = t;
      return x;
    }
    double dt = t - t_prev_;
    if (dt < 1e-6) dt = 1e-6;
    t_prev_ = t;
    const double dx = (x - x_prev_) / dt;
    const double a_d = alpha(d_cutoff_, dt);
    const double dx_hat = a_d * dx + (1.0 - a_d) * dx_prev_;
    const double cutoff = min_cutoff_ + beta_ * std::fabs(dx_hat);
    const double a = alpha(cutoff, dt);
    const double x_hat = a * x + (1.0 - a) * x_prev_;
    x_prev_ = x_hat;
    dx_prev_ = dx_hat;
    return x_hat;
  }

 private:
  static double alpha(double cutoff, double dt) {
    const double tau = 1.0 / (2.0 * 3.14159265358979323846 * cutoff);
    const double d = dt < 1e-6 ? 1e-6 : dt;
    return 1.0 / (1.0 + tau / d);
  }

  double min_cutoff_;
  double beta_;
  double d_cutoff_;
  bool has_prev_ = false;
  double x_prev_ = 0.0;
  double dx_prev_ = 0.0;
  double t_prev_ = 0.0;
};

}  // namespace camera_mask
