import XCTest
@testable import LiveMix

final class TaskRulesTests: XCTestCase {
    private func makeTask(
        status: TaskStatus = .running,
        progress: Double = 0,
        thresholds: [Double] = [35, 70, 100]
    ) -> CreationTask {
        CreationTask(
            id: "test",
            type: .clip,
            title: "测试任务",
            subtitle: nil,
            stages: [
                TaskStage(label: "一", logs: []),
                TaskStage(label: "二", logs: []),
                TaskStage(label: "三", logs: [])
            ],
            thresholds: thresholds,
            progress: progress,
            status: status,
            elapsed: 0,
            createdAt: Date()
        )
    }

    func testCurrentStageIndexUsesFirstUnreachedThreshold() {
        XCTAssertEqual(TaskRules.currentStageIndex(makeTask(progress: 0)), 0)
        XCTAssertEqual(TaskRules.currentStageIndex(makeTask(progress: 34.9)), 0)
        XCTAssertEqual(TaskRules.currentStageIndex(makeTask(progress: 35)), 1)
        XCTAssertEqual(TaskRules.currentStageIndex(makeTask(progress: 69)), 1)
        XCTAssertEqual(TaskRules.currentStageIndex(makeTask(progress: 70)), 2)
        XCTAssertEqual(TaskRules.currentStageIndex(makeTask(progress: 99)), 2)
    }

    func testCompletedTaskDisplaysEveryStageAsDone() {
        let task = makeTask(status: .done, progress: 100)
        XCTAssertEqual(TaskRules.displayStageIndex(task), task.stages.count)
        XCTAssertEqual(TaskRules.currentStageIndex(task), 0)
    }

    func testRetryResumesFromPreviousThreshold() {
        XCTAssertEqual(TaskRules.retryStartProgress(makeTask(progress: 0)), 0)
        XCTAssertEqual(TaskRules.retryStartProgress(makeTask(progress: 40)), 35)
        XCTAssertEqual(TaskRules.retryStartProgress(makeTask(progress: 62)), 60, accuracy: 0.001)
        XCTAssertEqual(
            TaskRules.retryStartProgress(makeTask(progress: 62, thresholds: [20, 40, 60, 80, 100])),
            60,
            accuracy: 0.001
        )
    }

    func testOnlyRunningAndQueuedAreActive() {
        XCTAssertTrue(TaskRules.isActive(makeTask(status: .running)))
        XCTAssertTrue(TaskRules.isActive(makeTask(status: .queued)))
        XCTAssertFalse(TaskRules.isActive(makeTask(status: .done)))
        XCTAssertFalse(TaskRules.isActive(makeTask(status: .failed)))
    }

    func testClockAndDurationFormatting() {
        XCTAssertEqual(Formatters.clock(0), "00:00")
        XCTAssertEqual(Formatters.clock(42), "00:42")
        XCTAssertEqual(Formatters.clock(2538), "42:18")
        XCTAssertEqual(Formatters.parseDuration("02:46:08"), 9968)
        XCTAssertEqual(Formatters.parseDuration("01:48"), 108)
    }

    func testApiKeyMasking() {
        XCTAssertEqual(Formatters.maskApiKey("sk-livemix-demo-xxxxxxxx"), "sk-liv••••xxxx")
        XCTAssertEqual(Formatters.maskApiKey("short"), "sh••••")
    }

    func testMockDataMatchesPrototypeShape() {
        XCTAssertEqual(MockData.initialSources.count, 2)
        XCTAssertEqual(MockData.initialWorks.count, 5)
        XCTAssertEqual(MockData.initialTasks.count, 3)
        XCTAssertEqual(MockData.initialTasks.filter { $0.status == .failed }.count, 1)
        XCTAssertEqual(MockData.stageTemplates[.clip]?.count, 3)
        XCTAssertEqual(MockData.stageTemplates[.mixcut]?.count, 5)
    }
}
