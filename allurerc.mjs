const historyPath = process.env.ALLURE_HISTORY_PATH || "";
const historyLimitRaw = Number.parseInt(process.env.ALLURE_HISTORY_LIMIT || "30", 10);
const historyLimit =
  Number.isFinite(historyLimitRaw) && historyLimitRaw >= 0 ? historyLimitRaw : 30;

export default {
  name: "DoW II: Last Stand — Test Report",
  output: process.env.ALLURE_REPORT_OUTPUT || "./out/allure-report",
  ...(historyPath
    ? {
        historyPath,
        historyLimit,
        appendHistory: process.env.ALLURE_APPEND_HISTORY !== "0",
      }
    : {}),
  plugins: {
    awesome: {
      options: {
        reportName: "DoW II: Last Stand — Allure Report",
        reportLanguage: "en",
        singleFile: process.env.ALLURE_SINGLE_FILE === "1",
        groupBy: ["epic", "feature", "story"],
        charts: [
          { type: "currentStatus", title: "Run Status" },
          { type: "statusDynamics", title: "Status Dynamics" },
          {
            type: "testingPyramid",
            title: "Testing Pyramid (module / integration / system)",
            layers: ["module", "integration", "system"],
          },
          { type: "testBaseGrowthDynamics", title: "Test Base Growth" },
        ],
      },
    },
  },
};
