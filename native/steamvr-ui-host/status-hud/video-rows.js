/* Local adaptation. Uses the original Valve SettingsRadioButtons component
 * passed by the shared settings bundle. No generic Valve settings writes. */
(() => {
    "use strict";
    const call = body => window.webkit.messageHandlers.mvrVideoSettings.postMessage(body);
    const APP = "steam.app.1533390";
    const isGorilla = key => location.pathname.endsWith("/mvr-video.html")
        ? window.MVRIntegratedVideo?.isGorillaApplication(key) === true
        : key === APP || key === "steam.1533390";
    const components = new WeakMap();
    function row(React, V) {
        if (components.has(React)) return components.get(React);
        const el = React.createElement;
        function Rows({appKey,physicsOnly=false,displayOnly=false}) {
            const visible = displayOnly || isGorilla(appKey);
            const allowPreview = !displayOnly && !physicsOnly;
            const [state, setState] = React.useState(null);
            const [error, setError] = React.useState("");
            const [busy, setBusy] = React.useState(false);
            const live = React.useRef(false);
            const sequence = React.useRef(0);
            const accepted = React.useRef(0);
            const commandBusy = React.useRef(false);
            function ingest(value, seq) {
                if (live.current && seq >= accepted.current) {
                    accepted.current = seq;
                    setState(value?.appKey === APP ? value : null);
                }
            }
            React.useEffect(() => {
                if (!visible) return;
                live.current = true;
                // A command may have completed while another application was selected.
                setBusy(commandBusy.current);
                setState(null);
                setError("");
                let inFlight = false;
                async function update() {
                    if (inFlight || commandBusy.current) return;
                    inFlight = true;
                    const seq = ++sequence.current;
                    try {
                        ingest(await call({op:"read"}), seq);
                    } catch (_) {
                        ingest(null, seq);
                    } finally { inFlight = false; }
                }
                update();
                const timer = setInterval(update, 250);
                return () => { live.current = false; clearInterval(timer); ++sequence.current; accepted.current = sequence.current; };
            }, [appKey, visible]);
            async function change(op, value) {
                if (!state || !visible || commandBusy.current) return;
                commandBusy.current = true;
                setBusy(true);
                setError("");
                const seq = ++sequence.current;
                // Discard reads started before this command, including failed reads.
                accepted.current = seq;
                try {
                    const reply = await call({op, value, appKey: APP, session:state.session, revision:state.revision});
                    ingest(reply.state, seq);
                    if (live.current && seq >= accepted.current) {
                        if (reply.result === "stale") setError("Settings changed. Select the rate again.");
                        else if (reply.result === "denied" || reply.result === "rejected") setError("The requested change was not applied.");
                    }
                } catch (_) {
                    if (live.current && seq >= accepted.current) setError("Settings backend unavailable.");
                } finally {
                    commandBusy.current = false;
                    if (live.current) setBusy(false);
                }
            }
            if (!visible) return null;
            const text = (label, value) => el(V.YO,{className:"SettingsItem"},
                el("div",{className:"Label"},label),el("div",{className:"ValueText"},value));
            if (!state) return physicsOnly ? null : el("div",{className:"MVRVideoRows"}, text("Refresh Rate (Hz)","Unavailable"));
            if (physicsOnly && !state.advancedSettings) return null;

            const f = new Intl.NumberFormat(undefined,{maximumFractionDigits:2});
            const controls = (label, items, value, op) => el(V.ym,{
                label, items, value, onChange:v => change(op,v)
            });
            const display = state.displayRoute === "native-index-display" && state.displayChoices.length > 1 &&
                state.selectedDisplay != null && !state.pendingDisplay && !busy
                ? controls("Refresh Rate (Hz)", state.displayChoices.map(value=>({value,sLabel:String(value)})),
                    state.selectedDisplay,"setDisplayHz")
                : text("Refresh Rate (Hz)",state.confirmedHz == null ? "Not connected" : f.format(state.confirmedHz)+" Hz");
            const physics = !displayOnly && state.advancedSettings
                ? state.confirmedHz != null || allowPreview
                    ? controls("Physics Rate (Hz)", state.physicsChoices.map(x=>({value:x.value,sLabel:x.label})),
                        state.divisor,"setPhysicsDivisor")
                    : text("Physics Rate (Hz)","Headset timing unavailable")
                : null;
            return el("div",{className:"MVRVideoRows","data-revision":state.revision,"data-session":state.session,
                 "aria-busy":busy ? "true":"false",style:physicsOnly?{marginBottom:"var(--settings-control-spacing)"}:undefined},
                 physicsOnly ? null : display,physics,
                 allowPreview && state.preview && state.advancedSettings ? el("div",{className:"SettingsItemValueInfo Left"},"144 Hz preview. Actual physics rate follows confirmed headset timing.") : null,
                 (!state.preview && !physicsOnly && state.status) || error
                     ? el("div",{className:"SettingsItemValueInfo Left",role:"status"},
                        [!state.preview && !physicsOnly ? state.status : "",error].filter(Boolean).join(" "))
                     : null);
        }
        components.set(React, Rows);
        return Rows;
    }
    window.MVRVideoSettings = Object.freeze({isGorilla,row});
})();
