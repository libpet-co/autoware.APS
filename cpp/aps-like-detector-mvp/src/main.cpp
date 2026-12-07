#include "detector_core.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <autoware_perception_msgs/msg/detected_objects.hpp>
#include <autoware_planning_msgs/msg/trajectory.hpp>
#include <geometry_msgs/msg/transform_stamped.hpp>
#include <nlohmann/json.hpp>
#include <rclcpp/rclcpp.hpp>
#include <std_msgs/msg/string.hpp>
#include <tf2/time.h>
#include <tf2_ros/buffer.h>
#include <tf2_ros/transform_listener.h>

namespace aps_detector {

namespace {

constexpr const char* kMeaningText =
    "point-cloud APS-like geometry plus optional path relation; not vehicle identity";
constexpr const char* kDefaultVehicleInfoPath =
    "/home/libpet-aps/autoware.APS/install/aps_vehicle_description/share/"
    "aps_vehicle_description/config/vehicle_info.param.yaml";

using SteadyClock = std::chrono::steady_clock;

double elapsed_sec(SteadyClock::time_point from, SteadyClock::time_point to) {
  return std::chrono::duration<double>(to - from).count();
}

}  // namespace

class ApsLikeDetectorNode final : public rclcpp::Node {
 public:
  ApsLikeDetectorNode() : Node("aps_like_detector_mvp") {
    this->declare_parameter<std::string>(
        "input_topic",
        "/perception/object_recognition/detection/clustering/objects");
    this->declare_parameter<std::string>(
        "trajectory_topic", "/planning/scenario_planning/trajectory");
    this->declare_parameter<std::string>(
        "output_topic", "/perception/aps_like_detector/result");
    this->declare_parameter<int64_t>("window_size", 10);
    this->declare_parameter<int64_t>("min_hits", 7);
    this->declare_parameter<int64_t>("min_samples", 5);
    this->declare_parameter<std::string>(
        "aps_model_vehicle_info_path", kDefaultVehicleInfoPath);

    model_info_path_ =
        this->get_parameter("aps_model_vehicle_info_path").as_string();
    try {
      model_geometry_ = load_aps_model_geometry(model_info_path_);
    } catch (const std::exception& exc) {
      throw std::runtime_error(
          std::string("cannot load APS model geometry from ") +
          model_info_path_ + ": " + exc.what());
    }
    const DetectorLimits model_defaults =
        aps_model_default_limits(model_geometry_);

    this->declare_parameter<double>("min_range_m", model_defaults.min_range);
    this->declare_parameter<double>("max_range_m", model_defaults.max_range);
    this->declare_parameter<double>(
        "prefilter_min_height_m", model_defaults.prefilter_min_height);
    this->declare_parameter<double>(
        "prefilter_max_height_m", model_defaults.prefilter_max_height);
    this->declare_parameter<double>(
        "min_visible_depth_m", model_defaults.min_depth);
    this->declare_parameter<double>(
        "max_visible_depth_m", model_defaults.max_depth);
    this->declare_parameter<double>(
        "max_footprint_aspect_ratio", model_defaults.max_footprint_aspect);
    this->declare_parameter<double>("min_width_m", model_defaults.min_width);
    this->declare_parameter<double>("max_width_m", model_defaults.max_width);
    this->declare_parameter<double>("min_height_m", model_defaults.min_height);
    this->declare_parameter<double>("max_height_m", model_defaults.max_height);
    this->declare_parameter<double>(
        "min_height_width_ratio", model_defaults.min_ratio);
    this->declare_parameter<double>(
        "max_height_width_ratio", model_defaults.max_ratio);

    this->declare_parameter<double>(
        "path_min_forward_m", model_defaults.path_min_forward);
    this->declare_parameter<double>(
        "path_max_forward_m", model_defaults.path_max_forward);
    this->declare_parameter<double>(
        "path_half_width_m", model_defaults.path_half_width);
    this->declare_parameter<double>(
        "trajectory_timeout_sec", model_defaults.trajectory_timeout);
    this->declare_parameter<double>(
        "path_close_range_max_forward_m", model_defaults.path_close_max_forward);
    this->declare_parameter<double>(
        "path_close_range_min_visible_depth_m",
        model_defaults.path_close_min_depth);
    this->declare_parameter<double>(
        "path_close_range_max_visible_depth_m",
        model_defaults.path_close_max_depth);
    this->declare_parameter<double>(
        "path_close_range_max_width_m", model_defaults.path_close_max_width);
    this->declare_parameter<double>(
        "path_close_range_min_height_m", model_defaults.path_close_min_height);
    this->declare_parameter<double>(
        "path_close_range_max_height_m", model_defaults.path_close_max_height);
    this->declare_parameter<double>(
        "path_close_range_min_height_width_ratio",
        model_defaults.path_close_min_ratio);
    this->declare_parameter<double>(
        "fallback_min_x_m", model_defaults.fallback_min_x);
    this->declare_parameter<double>(
        "fallback_max_abs_y_m", model_defaults.fallback_max_abs_y);

    this->declare_parameter<double>(
        "prototype_visible_depth_m", model_defaults.prototype_depth);
    this->declare_parameter<double>(
        "prototype_width_m", model_defaults.prototype_width);
    this->declare_parameter<double>(
        "prototype_height_m", model_defaults.prototype_height);

    window_size_ = static_cast<std::size_t>(
        std::max<int64_t>(1, this->get_parameter("window_size").as_int()));
    min_hits_ = static_cast<std::size_t>(
        std::max<int64_t>(1, this->get_parameter("min_hits").as_int()));
    min_samples_ = static_cast<std::size_t>(
        std::max<int64_t>(1, this->get_parameter("min_samples").as_int()));

    limits_.min_range = this->get_parameter("min_range_m").as_double();
    limits_.max_range = this->get_parameter("max_range_m").as_double();
    limits_.prefilter_min_height =
        this->get_parameter("prefilter_min_height_m").as_double();
    limits_.prefilter_max_height =
        this->get_parameter("prefilter_max_height_m").as_double();
    limits_.min_depth =
        this->get_parameter("min_visible_depth_m").as_double();
    limits_.max_depth =
        this->get_parameter("max_visible_depth_m").as_double();
    limits_.max_footprint_aspect =
        this->get_parameter("max_footprint_aspect_ratio").as_double();
    limits_.min_width = this->get_parameter("min_width_m").as_double();
    limits_.max_width = this->get_parameter("max_width_m").as_double();
    limits_.min_height = this->get_parameter("min_height_m").as_double();
    limits_.max_height = this->get_parameter("max_height_m").as_double();
    limits_.min_ratio =
        this->get_parameter("min_height_width_ratio").as_double();
    limits_.max_ratio =
        this->get_parameter("max_height_width_ratio").as_double();
    limits_.path_min_forward =
        this->get_parameter("path_min_forward_m").as_double();
    limits_.path_max_forward =
        this->get_parameter("path_max_forward_m").as_double();
    limits_.path_half_width =
        this->get_parameter("path_half_width_m").as_double();
    limits_.trajectory_timeout =
        this->get_parameter("trajectory_timeout_sec").as_double();
    limits_.path_close_max_forward =
        this->get_parameter("path_close_range_max_forward_m").as_double();
    limits_.path_close_min_depth =
        this->get_parameter("path_close_range_min_visible_depth_m").as_double();
    limits_.path_close_max_depth =
        this->get_parameter("path_close_range_max_visible_depth_m").as_double();
    limits_.path_close_max_width =
        this->get_parameter("path_close_range_max_width_m").as_double();
    limits_.path_close_min_height =
        this->get_parameter("path_close_range_min_height_m").as_double();
    limits_.path_close_max_height =
        this->get_parameter("path_close_range_max_height_m").as_double();
    limits_.path_close_min_ratio =
        this->get_parameter("path_close_range_min_height_width_ratio")
            .as_double();
    limits_.fallback_min_x =
        this->get_parameter("fallback_min_x_m").as_double();
    limits_.fallback_max_abs_y =
        this->get_parameter("fallback_max_abs_y_m").as_double();
    limits_.prototype_depth =
        this->get_parameter("prototype_visible_depth_m").as_double();
    limits_.prototype_width =
        this->get_parameter("prototype_width_m").as_double();
    limits_.prototype_height =
        this->get_parameter("prototype_height_m").as_double();

    const std::string input_topic =
        this->get_parameter("input_topic").as_string();
    const std::string trajectory_topic =
        this->get_parameter("trajectory_topic").as_string();
    const std::string output_topic =
        this->get_parameter("output_topic").as_string();

    const auto output_qos = rclcpp::QoS(rclcpp::KeepLast(1))
                                .reliable()
                                .transient_local();
    publisher_ =
        this->create_publisher<std_msgs::msg::String>(output_topic, output_qos);

    const auto sensor_qos = rclcpp::SensorDataQoS();
    objects_sub_ =
        this->create_subscription<autoware_perception_msgs::msg::DetectedObjects>(
            input_topic, sensor_qos,
            [this](const autoware_perception_msgs::msg::DetectedObjects::ConstSharedPtr msg) {
              this->on_objects(*msg);
            });
    trajectory_sub_ =
        this->create_subscription<autoware_planning_msgs::msg::Trajectory>(
            trajectory_topic, sensor_qos,
            [this](const autoware_planning_msgs::msg::Trajectory::ConstSharedPtr msg) {
              this->on_trajectory(*msg);
            });

    stale_timer_ = this->create_wall_timer(
        std::chrono::seconds(1),
        [this]() { this->publish_stale_if_needed(); });

    RCLCPP_INFO(
        this->get_logger(),
        "APS-like MVP v4 (C++) listening on %s and %s; publishing %s; model=%.3fx%.3fx%.3fm",
        input_topic.c_str(), trajectory_topic.c_str(), output_topic.c_str(),
        model_geometry_.length, model_geometry_.width, model_geometry_.height);
  }

 private:
  struct PathWorkContext {
    std::optional<geometry_msgs::msg::Transform> transform;
    double ego_s{0.0};
  };

  static double closeness(double value, double target, double tolerance) {
    return std::max(0.0, 1.0 - std::abs(value - target) / tolerance);
  }

  void on_trajectory(const autoware_planning_msgs::msg::Trajectory& msg) {
    trajectory_points_.clear();
    trajectory_points_.reserve(msg.points.size());
    for (const auto& pt : msg.points) {
      trajectory_points_.push_back(
          Point2D{pt.pose.position.x, pt.pose.position.y});
    }
    trajectory_frame_ = msg.header.frame_id;
    trajectory_received_ = SteadyClock::now();
    if (trajectory_points_.size() >= 2 && !tf_buffer_) {
      tf_buffer_ = std::make_unique<tf2_ros::Buffer>(
          this->get_clock(), tf2::durationFromSec(3.0));
      tf_listener_ = std::make_unique<tf2_ros::TransformListener>(
          *tf_buffer_, this, false);
    }
  }

  std::optional<CandidateMeasurement> measurement_from_object(
      const autoware_perception_msgs::msg::DetectedObject& obj) const {
    const auto& position = obj.kinematics.pose_with_covariance.pose.position;
    const auto& fp = obj.shape.footprint.points;
    const double height = static_cast<double>(obj.shape.dimensions.z);
    const double distance = std::hypot(position.x, position.y);

    if (!(fp.size() >= 3 &&
          0.5 * limits_.min_range <= distance &&
          distance <= 1.25 * limits_.max_range &&
          limits_.prefilter_min_height <= height &&
          height <= limits_.prefilter_max_height)) {
      return std::nullopt;
    }

    footprint_scratch_.clear();
    footprint_scratch_.reserve(fp.size());
    for (const auto& p : fp) {
      footprint_scratch_.push_back(Point2D{p.x, p.y});
    }
    const auto oriented_box = minimum_area_box(footprint_scratch_);
    if (!oriented_box.has_value() || oriented_box->long_side <= 0.0) {
      return std::nullopt;
    }

    const double short_side = oriented_box->short_side;
    const double long_side = oriented_box->long_side;
    const double angle = oriented_box->angle_rad;
    const double ratio = height / long_side;
    const StrictGateResult gates = strict_geometry_gate_results(
        distance, short_side, long_side, height, limits_);
    const std::vector<std::string> failed = gates.failed_names();
    const double score =
        0.40 * closeness(long_side, limits_.prototype_width, 0.22) +
        0.35 * closeness(height, limits_.prototype_height, 0.35) +
        0.25 * closeness(short_side, limits_.prototype_depth, 0.35);

    CandidateMeasurement m;
    m.x_m = position.x;
    m.y_m = position.y;
    m.z_m = position.z;
    m.range_m = distance;
    m.oriented_short_side_m = short_side;
    m.oriented_long_side_m = long_side;
    m.oriented_long_axis_deg = angle * (180.0 / 3.14159265358979323846);
    m.height_m = height;
    m.height_width_ratio = ratio;
    m.footprint_aspect_ratio = long_side / short_side;
    m.geometry_score = score;
    m.geometry_match = failed.empty();
    m.failed_gates = failed;
    return m;
  }

  std::pair<nlohmann::json, std::optional<PathWorkContext>>
  prepare_path_context(const std::string& object_frame) {
    if (!trajectory_received_.has_value() || trajectory_points_.size() < 2) {
      return {nlohmann::json{{"available", false}, {"reason", "NO_TRAJECTORY"}},
              std::nullopt};
    }
    const double age = elapsed_sec(*trajectory_received_, SteadyClock::now());
    nlohmann::json pub = {
        {"available", false},
        {"reason", "TRAJECTORY_STALE"},
        {"age_sec", round_3(age)},
        {"frame_id", trajectory_frame_},
        {"point_count", trajectory_points_.size()},
    };
    if (age > limits_.trajectory_timeout) {
      return {pub, std::nullopt};
    }
    if (trajectory_frame_.empty() || object_frame.empty()) {
      pub["reason"] = "FRAME_ID_MISSING";
      return {pub, std::nullopt};
    }

    std::optional<geometry_msgs::msg::Transform> tf_opt;
    Point2D ego_xy{0.0, 0.0};
    if (trajectory_frame_ != object_frame) {
      if (!tf_buffer_) {
        pub["reason"] = "TRANSFORM_UNAVAILABLE";
        return {pub, std::nullopt};
      }
      try {
        const auto stamped = tf_buffer_->lookupTransform(
            trajectory_frame_, object_frame, tf2::TimePointZero,
            tf2::durationFromSec(0.0));
        tf_opt = stamped.transform;
        ego_xy = transform_xy(0.0, 0.0, *tf_opt);
      } catch (const std::exception&) {
        pub["reason"] = "TRANSFORM_UNAVAILABLE";
        return {pub, std::nullopt};
      }
    }

    const auto ego_proj =
        project_point_to_polyline(ego_xy.x, ego_xy.y, trajectory_points_);
    if (!ego_proj.has_value()) {
      pub["reason"] = "EGO_PROJECTION_FAILED";
      return {pub, std::nullopt};
    }

    pub["available"] = true;
    pub["reason"] = "OK";
    return {pub, PathWorkContext{tf_opt, ego_proj->arc_length_m}};
  }

  void add_path_relation(
      CandidateMeasurement& candidate,
      const std::optional<PathWorkContext>& path_work) const {
    candidate.in_path_corridor.reset();
    candidate.path_forward_m.reset();
    candidate.path_lateral_m.reset();
    if (!path_work.has_value()) {
      return;
    }

    Point2D pt{candidate.x_m, candidate.y_m};
    if (path_work->transform.has_value()) {
      pt = transform_xy(pt.x, pt.y, *path_work->transform);
    }
    const auto proj =
        project_point_to_polyline(pt.x, pt.y, trajectory_points_);
    if (!proj.has_value()) {
      return;
    }

    const double forward = proj->arc_length_m - path_work->ego_s;
    const double lateral = proj->signed_lateral_m;
    candidate.path_forward_m = forward;
    candidate.path_lateral_m = lateral;
    candidate.in_path_corridor =
        (limits_.path_min_forward <= forward &&
         forward <= limits_.path_max_forward &&
         std::abs(lateral) <= limits_.path_half_width);
  }

  std::size_t required_hits() const {
    const double ratio =
        std::min(1.0, static_cast<double>(min_hits_) /
                          static_cast<double>(window_size_));
    return std::max<std::size_t>(
        1, static_cast<std::size_t>(
               std::ceil(ratio * static_cast<double>(history_.size()))));
  }

  void on_objects(
      const autoware_perception_msgs::msg::DetectedObjects& msg) {
    last_input_ = SteadyClock::now();
    auto [path_public, path_work] = prepare_path_context(msg.header.frame_id);

    measurements_scratch_.clear();
    for (const auto& obj : msg.objects) {
      auto m = measurement_from_object(obj);
      if (m.has_value()) {
        measurements_scratch_.push_back(std::move(*m));
      }
    }

    for (auto& m : measurements_scratch_) {
      add_path_relation(m, path_work);
      m.strict_geometry_match = m.geometry_match;
      m.strict_failed_gates = m.failed_gates;
      const bool close_path_match =
          path_close_range_geometry_match(m, limits_);
      m.path_close_range_match = close_path_match;
      if (m.strict_geometry_match) {
        m.geometry_rule = std::string("strict");
      } else if (close_path_match) {
        m.geometry_match = true;
        m.geometry_rule = std::string("path_close_range");
        m.failed_gates.clear();
      } else {
        m.geometry_rule.reset();
      }
      const bool fallback_match =
          (m.x_m >= limits_.fallback_min_x &&
           std::abs(m.y_m) <= limits_.fallback_max_abs_y);
      if (!path_work.has_value()) {
        m.fallback_forward_roi = fallback_match;
      } else {
        m.fallback_forward_roi.reset();
      }
      m.detection_match =
          m.geometry_match && (path_work.has_value() || fallback_match);
      if (m.geometry_match && !m.detection_match) {
        m.failed_gates = {"fallback_forward_roi"};
      }
    }

    const CandidateMeasurement* best_candidate = nullptr;
    const CandidateMeasurement* best_rejected = nullptr;
    const CandidateMeasurement* best_path_rejected = nullptr;

    auto cand_better = [](const CandidateMeasurement& a,
                          const CandidateMeasurement& b) {
      auto rank = [](const std::optional<bool>& rel) -> int {
        if (rel.has_value()) return *rel ? 0 : 2;
        return 1;
      };
      const int ra = rank(a.in_path_corridor);
      const int rb = rank(b.in_path_corridor);
      if (ra != rb) return ra < rb;
      if (a.geometry_score != b.geometry_score) {
        return a.geometry_score > b.geometry_score;
      }
      return a.range_m < b.range_m;
    };

    auto rej_better = [](const CandidateMeasurement& a,
                         const CandidateMeasurement& b) {
      if (a.failed_gates.size() != b.failed_gates.size()) {
        return a.failed_gates.size() < b.failed_gates.size();
      }
      if (a.geometry_score != b.geometry_score) {
        return a.geometry_score > b.geometry_score;
      }
      return a.range_m < b.range_m;
    };

    for (const auto& m : measurements_scratch_) {
      if (m.detection_match) {
        if (!best_candidate || cand_better(m, *best_candidate)) {
          best_candidate = &m;
        }
      } else {
        if (!best_rejected || rej_better(m, *best_rejected)) {
          best_rejected = &m;
        }
        if (m.in_path_corridor.has_value() && *m.in_path_corridor) {
          if (!best_path_rejected || rej_better(m, *best_path_rejected)) {
            best_path_rejected = &m;
          }
        }
      }
    }

    const bool instant_match = (best_candidate != nullptr);
    if (history_.size() >= window_size_) {
      history_.pop_front();
    }
    history_.push_back(instant_match);

    std::size_t hits = 0;
    for (bool h : history_) {
      if (h) ++hits;
    }
    const bool enough_samples = history_.size() >= min_samples_;
    const std::size_t req_hits = required_hits();
    const bool aps_like = enough_samples && hits >= req_hits;
    const double temporal_score =
        history_.empty()
            ? 0.0
            : static_cast<double>(hits) / static_cast<double>(history_.size());
    const double confidence =
        (aps_like && best_candidate != nullptr)
            ? best_candidate->geometry_score * temporal_score
            : 0.0;

    std::string state;
    if (!enough_samples) {
      state = "WARMING_UP";
    } else if (!aps_like) {
      state = "UNKNOWN";
    } else if (best_candidate == nullptr) {
      state = "APS_LIKE_TRACKING";
    } else if (best_candidate->in_path_corridor.has_value()) {
      state = *best_candidate->in_path_corridor ? "APS_LIKE_IN_PATH"
                                                : "APS_LIKE_OUTSIDE_PATH";
    } else {
      state = "APS_LIKE_PATH_UNKNOWN";
    }

    nlohmann::json aps_like_ahead_json;
    if (!aps_like) {
      aps_like_ahead_json = false;
    } else if (best_candidate == nullptr ||
               !best_candidate->in_path_corridor.has_value()) {
      aps_like_ahead_json = nullptr;
    } else {
      aps_like_ahead_json = *best_candidate->in_path_corridor;
    }

    nlohmann::json model_json = {
        {"footprint_aspect", round_4(model_geometry_.footprint_aspect)},
        {"height", round_4(model_geometry_.height)},
        {"length", round_4(model_geometry_.length)},
        {"width", round_4(model_geometry_.width)},
    };

    nlohmann::json payload = {
        {"aps_like", aps_like},
        {"aps_like_ahead", aps_like_ahead_json},
        {"state", state},
        {"confidence", round_4(confidence)},
        {"instant_match", instant_match},
        {"matched_frames", hits},
        {"window_frames", history_.size()},
        {"required_hits", req_hits},
        {"candidate",
         best_candidate ? best_candidate->to_rounded_json()
                        : nlohmann::json(nullptr)},
        {"best_rejected_candidate",
         best_rejected ? best_rejected->to_rounded_json()
                       : nlohmann::json(nullptr)},
        {"best_path_rejected_candidate",
         best_path_rejected ? best_path_rejected->to_rounded_json()
                            : nlohmann::json(nullptr)},
        {"path", path_public},
        {"geometry_method", "minimum_area_oriented_box"},
        {"aps_model_geometry_m", model_json},
        {"frame_id", msg.header.frame_id},
        {"source_stamp",
         {{"sec", msg.header.stamp.sec},
          {"nanosec", msg.header.stamp.nanosec}}},
        {"meaning", kMeaningText},
    };
    publish_json(payload);

    if (!last_state_.has_value() || *last_state_ != state) {
      const std::string path_reason = path_public["reason"].get<std::string>();
      RCLCPP_INFO(
          this->get_logger(),
          "state=%s hits=%zu/%zu instant_match=%s path=%s",
          state.c_str(), hits, history_.size(),
          instant_match ? "True" : "False", path_reason.c_str());
      last_state_ = state;
    }
  }

  void publish_json(const nlohmann::json& payload) {
    std_msgs::msg::String out;
    out.data = payload.dump();  // sorted keys, compact separators in nlohmann::json
    publisher_->publish(out);
  }

  void publish_stale_if_needed() {
    nlohmann::json age_json = nullptr;
    if (last_input_.has_value()) {
      const double age = elapsed_sec(*last_input_, SteadyClock::now());
      if (age <= 1.0) {
        return;
      }
      age_json = round_3(age);
    }
    publish_json(nlohmann::json{
        {"aps_like", false},
        {"aps_like_ahead", false},
        {"state", "INPUT_STALE"},
        {"confidence", 0.0},
        {"input_age_sec", age_json},
        {"meaning", kMeaningText},
    });
  }

  std::string model_info_path_;
  ModelGeometry model_geometry_;
  DetectorLimits limits_;
  std::size_t window_size_{10};
  std::size_t min_hits_{7};
  std::size_t min_samples_{5};
  std::deque<bool> history_;
  std::optional<SteadyClock::time_point> last_input_;
  std::optional<std::string> last_state_;

  std::vector<Point2D> trajectory_points_;
  std::string trajectory_frame_;
  std::optional<SteadyClock::time_point> trajectory_received_;
  std::unique_ptr<tf2_ros::Buffer> tf_buffer_;
  std::unique_ptr<tf2_ros::TransformListener> tf_listener_;

  // Reusable per-callback scratch buffers to avoid repeated heap churn
  mutable std::vector<Point2D> footprint_scratch_;
  std::vector<CandidateMeasurement> measurements_scratch_;

  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr publisher_;
  rclcpp::Subscription<autoware_perception_msgs::msg::DetectedObjects>::SharedPtr
      objects_sub_;
  rclcpp::Subscription<autoware_planning_msgs::msg::Trajectory>::SharedPtr
      trajectory_sub_;
  rclcpp::TimerBase::SharedPtr stale_timer_;
};

}  // namespace aps_detector

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--self-test") == 0) {
      return aps_detector::run_self_tests() ? 0 : 1;
    }
  }

  rclcpp::init(argc, argv);
  int exit_code = 0;
  try {
    auto node = std::make_shared<aps_detector::ApsLikeDetectorNode>();
    rclcpp::spin(node);
  } catch (const std::exception& exc) {
    std::cerr << "Fatal error: " << exc.what() << "\n";
    exit_code = 1;
  }
  if (rclcpp::ok()) {
    rclcpp::shutdown();
  }
  return exit_code;
}
