import { DIAGNOSTICS_ENABLED, createDiagnosticsRecorder, buildDiagnosticReport, diagnosticReportText } from "./diagnostics.js";
import { t } from "./localization.js";

// Diagnostics domain: bridge message recording, mismatch/fault announcement
// de-duplication and diagnostic report building. state stays with app.js.
// receive(message) records the message and detects newly observed faults.
// It returns true only to mean "recorded" — unlike the wallpaper/music
// domains the caller must keep routing afterwards (the original logic
// records without consuming the message).
export function createAppDiagnostics({ showNotice }) {
  const diagnosticsRecorder = createDiagnosticsRecorder({ enabled: DIAGNOSTICS_ENABLED });
  const announcedMismatches = new Set(); // was announcedDiagnosticMismatches in app.js
  const announcedFaults = new Set(); // was announcedDiagnosticFaults in app.js
  const diagnostics = {
    ...diagnosticsRecorder,
    clear() {
      announcedMismatches.clear();
      announcedFaults.clear();
      diagnosticsRecorder.clear();
    },
    buildReport: options => buildDiagnosticReport({
      ...options,
      version: "1.1.6",
      events: diagnosticsRecorder.list(),
      health: diagnosticsRecorder.health(),
      native: diagnosticsRecorder.native(),
      mismatches: diagnosticsRecorder.mismatches(),
    }),
    text: diagnosticReportText,
  };
  function receive(message) {
    if (!DIAGNOSTICS_ENABLED) return true;
    const previousEvents = new Set(diagnosticsRecorder.list().map(event =>
      `${event.type}|${event.firstAt}|${JSON.stringify(event.details)}`));
    const previousNativeEvents = new Set(diagnosticsRecorder.native().events.map(event =>
      `${event.module||''}|${event.kind}|${event.firstAt||event.at}|${event.error||''}|${event.expected||''}|${event.actual||''}`));
    diagnosticsRecorder.record(message);
    const newLocalIssue = diagnosticsRecorder.list().find(event => {
      const key = `${event.type}|${event.firstAt}|${JSON.stringify(event.details)}`;
      return !previousEvents.has(key) &&
        (event.details?.error || event.details?.catalogError || event.details?.kind === 'effect-mismatch');
    });
    const newNativeIssue = diagnosticsRecorder.native().events.find(event => {
      if (event.kind !== 'error' && event.kind !== 'effect-mismatch') return false;
      const key = `${event.module||''}|${event.kind}|${event.firstAt||event.at}|${event.error||''}|${event.expected||''}|${event.actual||''}`;
      return !previousNativeEvents.has(key);
    });
    let showedMismatchNotice = false;
    if (message.type === 'diagnostics-state' || message.type?.endsWith('-state')) {
      const current = diagnosticsRecorder.mismatches();
      const currentKeys = new Set(current.map(item => JSON.stringify([item.component, item.expected, item.actual])));
      const newlyDetected = [];
      for (const mismatch of current) {
        const key = JSON.stringify([mismatch.component, mismatch.expected, mismatch.actual]);
        if (!announcedMismatches.has(key)) {
          announcedFaults.add([mismatch.component, 'effect-mismatch', mismatch.expected, mismatch.actual].join('|'));
          newlyDetected.push(mismatch);
        }
        announcedMismatches.add(key);
      }
      if (newlyDetected.length) {
        showedMismatchNotice = true;
        const mismatch = newlyDetected[0];
        const component = ({dock:'Dock',taskbar:t('任务栏','Taskbar'),wallpaper:t('壁纸','Wallpaper')})[mismatch.component] || mismatch.component;
        showNotice(newlyDetected.length > 1
          ? t(`诊断发现 ${newlyDetected.length} 个效果不一致，包括 ${component}（当前状态：${mismatch.actual}）`,
            `Diagnostics found ${newlyDetected.length} effect mismatches, including ${component} (observed: ${mismatch.actual}).`)
          : t(`诊断发现 ${component} 已启用，但当前状态与预期不符（${mismatch.actual}）`,
            `Diagnostics found ${component} enabled, but its observed state differs from the expected effect (${mismatch.actual}).`));
      }
      for (const key of [...announcedMismatches]) if (!currentKeys.has(key)) announcedMismatches.delete(key);
      for (const key of [...announcedFaults]) {
        const parts = key.split('|');
        if (parts[1] === 'effect-mismatch' && !currentKeys.has(JSON.stringify([parts[0], parts[2], parts[3]])))
          announcedFaults.delete(key);
      }
    }
    const issue = newLocalIssue ? {
      module: newLocalIssue.type.replace(/-state$/, ''), kind: newLocalIssue.details?.kind || 'error',
      expected: newLocalIssue.details?.expected || '', actual: newLocalIssue.details?.actual || '',
      error: newLocalIssue.details?.error || newLocalIssue.details?.catalogError || newLocalIssue.details?.status || '',
    } : newNativeIssue;
    const issueKey = issue ? (issue.kind === 'effect-mismatch'
      ? [issue.module||'', issue.kind||'', issue.expected||'', issue.actual||''].join('|')
      : [issue.module||'', issue.kind||'', issue.expected||'', issue.actual||'', issue.error||''].join('|')) : '';
    if (issue && !showedMismatchNotice && !announcedFaults.has(issueKey)) {
      announcedFaults.add(issueKey);
      showNotice(t('Lume 发现组件运行异常，诊断记录已保存。打开“诊断与维护”查看详情。',
        'Lume detected a component fault and saved diagnostic details. Open Diagnostics & maintenance to review them.'));
    }
    if (message.type === 'diagnostics-state' && diagnosticsRecorder.native().events.length === 0 &&
      diagnosticsRecorder.native().mismatches.length === 0) announcedFaults.clear();
    return true;
  }
  return { diagnostics, receive };
}
