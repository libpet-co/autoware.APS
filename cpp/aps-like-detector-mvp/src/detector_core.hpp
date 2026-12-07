#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <geometry_msgs/msg/transform.hpp>
#include <nlohmann/json.hpp>

namespace aps_detector {

struct Point2D {
  double x{0.0};
  double y{0.0};
};

struct ModelGeometry {
  double length{0.0};
  double width{0.0};
  double height{0.0};
  double footprint_aspect{0.0};
};

struct DetectorLimits {
  double min_range{0.5};
  double max_range{8.0};
  double prefilter_min_height{0.0};
  double prefilter_max_height{0.0};
  double min_depth{0.0};
  double max_depth{0.0};
  double max_footprint_aspect{0.0};
  double min_width{0.0};
  double max_width{0.0};
  double min_height{0.0};
  double max_height{0.0};
  double min_ratio{0.0};
  double max_ratio{0.0};

  double path_min_forward{0.5};
  double path_max_forward{8.0};
  double path_half_width{1.2};
  double trajectory_timeout{1.0};
  double path_close_max_forward{2.5};
  double path_close_min_depth{0.0};
  double path_close_max_depth{0.0};
  double path_close_max_width{0.0};
  double path_close_min_height{0.0};
  double path_close_max_height{0.0};
  double path_close_min_ratio{0.0};

  double fallback_min_x{0.0};
  double fallback_max_abs_y{2.5};

  double prototype_depth{0.0};
  double prototype_width{0.0};
  double prototype_height{0.0};
};

struct OrientedBox {
  double short_side{0.0};
  double long_side{0.0};
  double angle_rad{0.0};
};

struct ProjectionResult {
  double arc_length_m{0.0};
  double signed_lateral_m{0.0};
};

struct StrictGateResult {
  bool range{false};
  bool visible_depth{false};
  bool width{false};
  bool height{false};
  bool height_width_ratio{false};
  bool footprint_aspect_ratio{false};

  std::vector<std::string> failed_names() const;
};

struct CandidateMeasurement {
  double x_m{0.0};
  double y_m{0.0};
  double z_m{0.0};
  double range_m{0.0};
  double oriented_short_side_m{0.0};
  double oriented_long_side_m{0.0};
  double oriented_long_axis_deg{0.0};
  double height_m{0.0};
  double height_width_ratio{0.0};
  double footprint_aspect_ratio{0.0};
  double geometry_score{0.0};

  bool strict_geometry_match{false};
  std::vector<std::string> strict_failed_gates;

  std::optional<bool> in_path_corridor;
  std::optional<double> path_forward_m;
  std::optional<double> path_lateral_m;

  bool path_close_range_match{false};
  bool geometry_match{false};
  std::optional<std::string> geometry_rule;
  std::vector<std::string> failed_gates;
  std::optional<bool> fallback_forward_roi;
  bool detection_match{false};

  nlohmann::json to_rounded_json() const;
};

inline double round_4(double val) {
  double r = std::nearbyint(val * 10000.0) / 10000.0;
  return (r == 0.0) ? 0.0 : r;
}

inline double round_3(double val) {
  double r = std::nearbyint(val * 1000.0) / 1000.0;
  return (r == 0.0) ? 0.0 : r;
}

ModelGeometry load_aps_model_geometry(const std::string& path);
ModelGeometry model_geometry_from_values(
    double wheel_base, double wheel_tread,
    double front_overhang, double rear_overhang,
    double left_overhang, double right_overhang,
    double vehicle_height);
DetectorLimits aps_model_default_limits(const ModelGeometry& model);

std::optional<OrientedBox> minimum_area_box(const std::vector<Point2D>& points);
std::optional<ProjectionResult> project_point_to_polyline(
    double x, double y, const std::vector<Point2D>& points);
Point2D transform_xy(double x, double y, const geometry_msgs::msg::Transform& tf);

StrictGateResult strict_geometry_gate_results(
    double distance, double short_side, double long_side,
    double height, const DetectorLimits& limits);

bool path_close_range_geometry_match(
    const CandidateMeasurement& candidate, const DetectorLimits& limits);

bool run_self_tests();

}  // namespace aps_detector
