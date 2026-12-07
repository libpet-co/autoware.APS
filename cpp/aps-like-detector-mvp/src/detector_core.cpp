#include "detector_core.hpp"

#include <algorithm>
#include <cassert>
#include <cfenv>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>

#include <yaml-cpp/yaml.h>

namespace aps_detector {

namespace {

constexpr double kPi = 3.14159265358979323846;

double normalize_angle_rad(double angle) {
  constexpr double kTwoPi = 2.0 * kPi;
  double shifted = std::fmod(angle + kPi, kTwoPi);
  if (shifted < 0.0) {
    shifted += kTwoPi;
  }
  if (shifted >= kTwoPi) {
    shifted -= kTwoPi;
  }
  return shifted - kPi;
}

bool is_close(double a, double b, double abs_tol) {
  return std::abs(a - b) <= abs_tol;
}

}  // namespace

std::vector<std::string> StrictGateResult::failed_names() const {
  std::vector<std::string> out;
  out.reserve(6);
  // Preserve Python insertion order from strict_geometry_gate_results()
  if (!range) out.emplace_back("range");
  if (!visible_depth) out.emplace_back("visible_depth");
  if (!width) out.emplace_back("width");
  if (!height) out.emplace_back("height");
  if (!height_width_ratio) out.emplace_back("height_width_ratio");
  if (!footprint_aspect_ratio) out.emplace_back("footprint_aspect_ratio");
  return out;
}

nlohmann::json CandidateMeasurement::to_rounded_json() const {
  nlohmann::json j;
  j["x_m"] = round_4(x_m);
  j["y_m"] = round_4(y_m);
  j["z_m"] = round_4(z_m);
  j["range_m"] = round_4(range_m);
  j["oriented_short_side_m"] = round_4(oriented_short_side_m);
  j["oriented_long_side_m"] = round_4(oriented_long_side_m);
  j["oriented_long_axis_deg"] = round_4(oriented_long_axis_deg);
  j["height_m"] = round_4(height_m);
  j["height_width_ratio"] = round_4(height_width_ratio);
  j["footprint_aspect_ratio"] = round_4(footprint_aspect_ratio);
  j["geometry_score"] = round_4(geometry_score);
  j["geometry_match"] = geometry_match;
  j["failed_gates"] = failed_gates;
  j["in_path_corridor"] =
      in_path_corridor.has_value() ? nlohmann::json(*in_path_corridor) : nlohmann::json(nullptr);
  j["path_forward_m"] =
      path_forward_m.has_value() ? nlohmann::json(round_4(*path_forward_m)) : nlohmann::json(nullptr);
  j["path_lateral_m"] =
      path_lateral_m.has_value() ? nlohmann::json(round_4(*path_lateral_m)) : nlohmann::json(nullptr);
  j["strict_geometry_match"] = strict_geometry_match;
  j["strict_failed_gates"] = strict_failed_gates;
  j["path_close_range_match"] = path_close_range_match;
  j["geometry_rule"] =
      geometry_rule.has_value() ? nlohmann::json(*geometry_rule) : nlohmann::json(nullptr);
  j["fallback_forward_roi"] =
      fallback_forward_roi.has_value() ? nlohmann::json(*fallback_forward_roi) : nlohmann::json(nullptr);
  j["detection_match"] = detection_match;
  return j;
}

ModelGeometry model_geometry_from_values(
    double wheel_base, double wheel_tread,
    double front_overhang, double rear_overhang,
    double left_overhang, double right_overhang,
    double vehicle_height) {
  const double length = front_overhang + wheel_base + rear_overhang;
  const double width = left_overhang + wheel_tread + right_overhang;
  const double height = vehicle_height;
  if (!std::isfinite(length) || length <= 0.0 ||
      !std::isfinite(width) || width <= 0.0 ||
      !std::isfinite(height) || height <= 0.0) {
    throw std::runtime_error("APS model dimensions must be finite and positive");
  }
  const double min_lw = std::min(length, width);
  const double max_lw = std::max(length, width);
  return ModelGeometry{length, width, height, max_lw / min_lw};
}

ModelGeometry load_aps_model_geometry(const std::string& path) {
  YAML::Node root = YAML::LoadFile(path);
  if (!root.IsMap()) {
    throw std::runtime_error("APS model vehicle-info file must contain a mapping");
  }
  YAML::Node params = root["/**"]["ros__parameters"];
  if (!params || !params.IsMap()) {
    throw std::runtime_error("Missing /**.ros__parameters in vehicle-info file");
  }
  return model_geometry_from_values(
      params["wheel_base"].as<double>(),
      params["wheel_tread"].as<double>(),
      params["front_overhang"].as<double>(),
      params["rear_overhang"].as<double>(),
      params["left_overhang"].as<double>(),
      params["right_overhang"].as<double>(),
      params["vehicle_height"].as<double>());
}

DetectorLimits aps_model_default_limits(const ModelGeometry& model) {
  DetectorLimits lim;
  const double length = model.length;
  const double width = model.width;
  const double height = model.height;
  const double height_width_ratio = height / width;

  lim.min_range = 0.5;
  lim.max_range = 8.0;
  lim.prefilter_min_height = 0.55 * height;
  lim.prefilter_max_height = 1.25 * height;
  lim.min_depth = 0.17 * length;
  lim.max_depth = 0.68 * length;
  lim.max_footprint_aspect = 1.20 * model.footprint_aspect;
  lim.min_width = 0.74 * width;
  lim.max_width = 1.27 * width;
  lim.min_height = 0.84 * height;
  lim.max_height = 1.02 * height;
  lim.min_ratio = 0.68 * height_width_ratio;
  lim.max_ratio = 1.26 * height_width_ratio;

  lim.path_min_forward = 0.5;
  lim.path_max_forward = 8.0;
  lim.path_half_width = 1.2;
  lim.trajectory_timeout = 1.0;
  lim.path_close_max_forward = 2.5;
  lim.path_close_min_depth = 0.47 * length;
  lim.path_close_max_depth = 0.64 * length;
  lim.path_close_max_width = 1.64 * width;
  lim.path_close_min_height = 0.84 * height;
  lim.path_close_max_height = 0.94 * height;
  lim.path_close_min_ratio = 0.53 * height_width_ratio;

  lim.fallback_min_x = 0.0;
  lim.fallback_max_abs_y = 2.5;

  lim.prototype_depth = 0.31 * length;
  lim.prototype_width = 0.95 * width;
  lim.prototype_height = 0.88 * height;
  return lim;
}

std::optional<OrientedBox> minimum_area_box(const std::vector<Point2D>& points) {
  const std::size_t n = points.size();
  if (n < 3) {
    return std::nullopt;
  }
  bool has_best = false;
  double best_area = 0.0;
  double best_short = 0.0;
  double best_long = 0.0;
  double best_angle = 0.0;

  for (std::size_t i = 0; i < n; ++i) {
    const Point2D& p = points[i];
    const Point2D& next_p = points[(i + 1) % n];
    const double edge_angle = std::atan2(next_p.y - p.y, next_p.x - p.x);
    const double cosine = std::cos(edge_angle);
    const double sine = std::sin(edge_angle);

    double min_rx = std::numeric_limits<double>::infinity();
    double max_rx = -std::numeric_limits<double>::infinity();
    double min_ry = std::numeric_limits<double>::infinity();
    double max_ry = -std::numeric_limits<double>::infinity();

    for (const Point2D& item : points) {
      const double rx = item.x * cosine + item.y * sine;
      const double ry = -item.x * sine + item.y * cosine;
      min_rx = std::min(min_rx, rx);
      max_rx = std::max(max_rx, rx);
      min_ry = std::min(min_ry, ry);
      max_ry = std::max(max_ry, ry);
    }

    const double extent_x = max_rx - min_rx;
    const double extent_y = max_ry - min_ry;
    if (extent_x <= 0.0 || extent_y <= 0.0) {
      continue;
    }

    const double short_side = std::min(extent_x, extent_y);
    const double long_side = std::max(extent_x, extent_y);
    const double long_angle = (extent_x >= extent_y) ? edge_angle : (edge_angle + kPi / 2.0);
    const double area = extent_x * extent_y;
    if (!has_best || area < best_area) {
      has_best = true;
      best_area = area;
      best_short = short_side;
      best_long = long_side;
      best_angle = long_angle;
    }
  }

  if (!has_best) {
    return std::nullopt;
  }
  return OrientedBox{best_short, best_long, normalize_angle_rad(best_angle)};
}

std::optional<ProjectionResult> project_point_to_polyline(
    double x, double y, const std::vector<Point2D>& points) {
  if (points.size() < 2) {
    return std::nullopt;
  }
  bool has_best = false;
  double best_dist_sq = 0.0;
  double best_s = 0.0;
  double best_lat = 0.0;
  double cumulative = 0.0;

  for (std::size_t i = 0; i + 1 < points.size(); ++i) {
    const Point2D& first = points[i];
    const Point2D& second = points[i + 1];
    const double dx = second.x - first.x;
    const double dy = second.y - first.y;
    const double len_sq = dx * dx + dy * dy;
    if (len_sq <= 1e-9) {
      continue;
    }
    const double len = std::sqrt(len_sq);
    double fraction = ((x - first.x) * dx + (y - first.y) * dy) / len_sq;
    fraction = std::max(0.0, std::min(1.0, fraction));
    const double nearest_x = first.x + fraction * dx;
    const double nearest_y = first.y + fraction * dy;
    const double residual_x = x - nearest_x;
    const double residual_y = y - nearest_y;
    const double dist_sq = residual_x * residual_x + residual_y * residual_y;
    const double signed_lat = (dx * residual_y - dy * residual_x) / len;
    if (!has_best || dist_sq < best_dist_sq) {
      has_best = true;
      best_dist_sq = dist_sq;
      best_s = cumulative + fraction * len;
      best_lat = signed_lat;
    }
    cumulative += len;
  }

  if (!has_best) {
    return std::nullopt;
  }
  return ProjectionResult{best_s, best_lat};
}

Point2D transform_xy(double x, double y, const geometry_msgs::msg::Transform& tf) {
  const auto& q = tf.rotation;
  const double yaw = std::atan2(
      2.0 * (q.w * q.z + q.x * q.y),
      1.0 - 2.0 * (q.y * q.y + q.z * q.z));
  const double cosine = std::cos(yaw);
  const double sine = std::sin(yaw);
  return Point2D{
      tf.translation.x + cosine * x - sine * y,
      tf.translation.y + sine * x + cosine * y,
  };
}

StrictGateResult strict_geometry_gate_results(
    double distance, double short_side, double long_side,
    double height, const DetectorLimits& limits) {
  const double ratio = height / long_side;
  const double footprint_aspect = long_side / short_side;
  StrictGateResult r;
  r.range = (limits.min_range <= distance && distance <= limits.max_range);
  r.visible_depth = (limits.min_depth <= short_side && short_side <= limits.max_depth);
  r.width = (limits.min_width <= long_side && long_side <= limits.max_width);
  r.height = (limits.min_height <= height && height <= limits.max_height);
  r.height_width_ratio = (limits.min_ratio <= ratio && ratio <= limits.max_ratio);
  r.footprint_aspect_ratio = (footprint_aspect <= limits.max_footprint_aspect);
  return r;
}

bool path_close_range_geometry_match(
    const CandidateMeasurement& candidate, const DetectorLimits& limits) {
  if (!candidate.in_path_corridor.has_value() || !(*candidate.in_path_corridor)) {
    return false;
  }
  if (candidate.strict_failed_gates.size() != 2) {
    return false;
  }
  const std::set<std::string> failed_set(
      candidate.strict_failed_gates.begin(), candidate.strict_failed_gates.end());
  if (failed_set != std::set<std::string>{"width", "height_width_ratio"}) {
    return false;
  }
  if (!candidate.path_forward_m.has_value()) {
    return false;
  }
  const double pf = *candidate.path_forward_m;
  return (limits.path_min_forward <= pf && pf <= limits.path_close_max_forward) &&
         (limits.path_close_min_depth <= candidate.oriented_short_side_m &&
          candidate.oriented_short_side_m <= limits.path_close_max_depth) &&
         (limits.max_width < candidate.oriented_long_side_m &&
          candidate.oriented_long_side_m <= limits.path_close_max_width) &&
         (limits.path_close_min_height <= candidate.height_m &&
          candidate.height_m <= limits.path_close_max_height) &&
         (limits.path_close_min_ratio <= candidate.height_width_ratio &&
          candidate.height_width_ratio < limits.min_ratio);
}

bool run_self_tests() {
  const auto model = model_geometry_from_values(
      0.30, 0.445, 0.386, 0.492, 0.113, 0.113, 1.7638);
  if (!is_close(model.length, 1.178, 1e-9) ||
      !is_close(model.width, 0.671, 1e-9) ||
      !is_close(model.height, 1.7638, 1e-9)) {
    std::cerr << "FAIL: model geometry\n";
    return false;
  }
  const auto model_limits = aps_model_default_limits(model);

  const double angle = 42.0 * kPi / 180.0;
  const double cosine = std::cos(angle);
  const double sine = std::sin(angle);
  const std::vector<Point2D> base_rect = {
      {-0.34, -0.33}, {0.34, -0.33}, {0.34, 0.33}, {-0.34, 0.33}
  };
  std::vector<Point2D> rectangle;
  rectangle.reserve(base_rect.size());
  for (const auto& pt : base_rect) {
    rectangle.push_back(Point2D{pt.x * cosine - pt.y * sine, pt.x * sine + pt.y * cosine});
  }
  const auto box = minimum_area_box(rectangle);
  if (!box.has_value() || !is_close(box->short_side, 0.66, 1e-6) ||
      !is_close(box->long_side, 0.68, 1e-6)) {
    std::cerr << "FAIL: minimum_area_box\n";
    return false;
  }

  const std::vector<Point2D> curved_path = {
      {0.0, 0.0}, {2.0, 0.0}, {4.0, 2.0}, {4.0, 4.0}
  };
  const auto ego = project_point_to_polyline(0.0, 0.0, curved_path);
  const auto ahead = project_point_to_polyline(3.0, 1.0, curved_path);
  if (!ego.has_value() || !ahead.has_value() ||
      !(ahead->arc_length_m - ego->arc_length_m > 2.0) ||
      !(std::abs(ahead->signed_lateral_m) < 1e-6)) {
    std::cerr << "FAIL: curved_path ahead\n";
    return false;
  }
  const auto outside = project_point_to_polyline(1.0, -1.5, curved_path);
  if (!outside.has_value() || !(std::abs(outside->signed_lateral_m) > 1.2)) {
    std::cerr << "FAIL: curved_path outside\n";
    return false;
  }

  if (!strict_geometry_gate_results(3.0, 0.66, 0.68, 1.55, model_limits).failed_names().empty()) {
    std::cerr << "FAIL: strict_geometry_gate full\n";
    return false;
  }
  if (!strict_geometry_gate_results(1.34, 0.3335, 0.6255, 1.5193, model_limits).failed_names().empty()) {
    std::cerr << "FAIL: strict_geometry_gate partial\n";
    return false;
  }
  {
    const auto failed = strict_geometry_gate_results(3.44, 0.2834, 0.6455, 1.4333, model_limits).failed_names();
    const std::set<std::string> got(failed.begin(), failed.end());
    if (got != std::set<std::string>{"height", "footprint_aspect_ratio"}) {
      std::cerr << "FAIL: human_confuser_gates\n";
      return false;
    }
  }
  {
    const auto failed = strict_geometry_gate_results(1.36, 0.4441, 0.6075, 1.3654, model_limits).failed_names();
    const std::set<std::string> got(failed.begin(), failed.end());
    if (got != std::set<std::string>{"height"}) {
      std::cerr << "FAIL: low_profile_confuser_gates\n";
      return false;
    }
  }

  CandidateMeasurement close_candidate;
  close_candidate.in_path_corridor = true;
  close_candidate.strict_failed_gates = {"width", "height_width_ratio"};
  close_candidate.path_forward_m = 1.4;
  close_candidate.oriented_short_side_m = 0.63;
  close_candidate.oriented_long_side_m = 0.94;
  close_candidate.height_m = 1.52;
  close_candidate.height_width_ratio = 1.62;
  if (!path_close_range_geometry_match(close_candidate, model_limits)) {
    std::cerr << "FAIL: close_candidate positive\n";
    return false;
  }
  {
    auto rej = close_candidate;
    rej.in_path_corridor = false;
    if (path_close_range_geometry_match(rej, model_limits)) return false;
  }
  {
    auto rej = close_candidate;
    rej.path_forward_m = 2.6;
    if (path_close_range_geometry_match(rej, model_limits)) return false;
  }
  {
    auto rej = close_candidate;
    rej.oriented_long_side_m = 1.11;
    if (path_close_range_geometry_match(rej, model_limits)) return false;
  }
  {
    auto rej = close_candidate;
    rej.strict_failed_gates = {"width", "height_width_ratio", "height"};
    if (path_close_range_geometry_match(rej, model_limits)) return false;
  }

  std::cout
      << "self_test=PASS oriented_box=PASS curved_path_projection=PASS "
         "aps_model_geometry=PASS partial_aps_gate=PASS human_confuser_gate=PASS "
         "low_profile_confuser_gate=PASS path_close_range_rule=PASS\n";
  return true;
}

}  // namespace aps_detector
