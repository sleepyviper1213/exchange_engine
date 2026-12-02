#include "configuration.hpp"

#include "foundation/logging/settings.hpp"
#include "foundation/metrics/settings.hpp"

#include <CLI/CLI.hpp>

#include <string>

namespace exchange::app {

void add_configuration(CLI::App &app, foundation::logging::settings &log_settings,
					   foundation::metrics::settings &metrics_settings) {
	app.set_config("--config",
				   DEFAULT_CONFIG_PATH,
				   "INI file to read settings from",
				   false);
	app.add_option("--log-level", log_settings.level, "Verbosity")
		->check(CLI::IsMember(
			{"trace", "debug", "info", "warn", "error", "critical", "off"}))
		->capture_default_str()
		->group("Logging");
	app.add_option("--log-file",
				   log_settings.log_file,
				   "Log file; empty disables the file sink")
		->capture_default_str()
		->group("Logging");
	app.add_option("--log-name",
				   log_settings.logger_name,
				   "Logger name, as it appears in the log pattern")
		->capture_default_str()
		->group("Logging");
	app.add_option("--log-backtrace",
				   log_settings.backtrace,
				   "Messages held back for a dump on failure; 0 disables")
		->capture_default_str()
		->group("Logging");
	app.add_flag("!--log-sync",
				 log_settings.async,
				 "Format and write log lines on the thread that logged them, "
				 "instead of on a background thread. Slower on the trading "
				 "path; loses nothing on a crash")
		->group("Logging");
	app.add_option("--log-queue",
				   log_settings.async_queue,
				   "Lines the background log queue holds before the oldest are "
				   "dropped")
		->capture_default_str()
		->group("Logging");
	app.add_flag("--log-json",
				 log_settings.structured,
				 "One escaped JSON object per line, for a log a machine "
				 "ingests rather than a terminal someone reads")
		->capture_default_str()
		->group("Logging");

	app.add_flag("--metrics-enabled",
				 metrics_settings.enabled,
				 "Periodically write a Prometheus text exposition file")
		->capture_default_str()
		->group("Metrics");
	app.add_option("--metrics-file",
				   metrics_settings.output_file,
				   "Path overwritten with the current metrics on every "
				   "interval")
		->capture_default_str()
		->group("Metrics");
	app.add_option("--metrics-interval-ms",
				   metrics_settings.interval_ms,
				   "How often the metrics file is rewritten")
		->capture_default_str()
		->group("Metrics");
	app.add_option("--metrics-drain-p99-budget-ns",
				   metrics_settings.drain_p99_budget_ns,
				   "Warn if drain p99 latency exceeds this many "
				   "nanoseconds; 0 disables the check")
		->capture_default_str()
		->group("Metrics");
	app.add_option("--metrics-drain-p999-budget-ns",
				   metrics_settings.drain_p999_budget_ns,
				   "Warn if drain p99.9 latency exceeds this many "
				   "nanoseconds; 0 disables the check")
		->capture_default_str()
		->group("Metrics");
	app.add_option("--metrics-drain-max-budget-ns",
				   metrics_settings.drain_max_budget_ns,
				   "Warn if drain max latency exceeds this many "
				   "nanoseconds; 0 disables the check")
		->capture_default_str()
		->group("Metrics");
}

} // namespace exchange::app
