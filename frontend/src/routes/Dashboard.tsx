import { useCallback, useEffect, useRef, useState } from 'react';
import { useParams } from 'react-router-dom';
import { AlertTriangle, CheckCircle2, WifiOff } from 'lucide-react';
import { ApiError, api } from '../api/client';
import { AppHeader } from '../components/AppHeader';
import { LoginForm } from '../components/LoginForm';
import { ScoreGauge } from '../components/ScoreGauge';
import { SensorCard } from '../components/SensorCard';
import { SmartInsightsPanel } from '../components/SmartInsightsPanel';
import { useAuth } from '../context/AuthContext';
import {
    METRIC_LIST,
    type ConnectionStatus,
    type DashboardCurrentResponse,
    type DeviceConfig,
    type MetricKey,
    type OperatingMode,
    type TelemetryPoint,
} from '../types/atmodesq';

interface DashboardProps {
    refreshIntervalMs?: number;
}

const SESSION_EXPIRED_MESSAGE =
    'Přihlášení vypršelo. Přihlaste se prosím znovu.';
const SLOW_REFRESH_MS = 60_000;
const TREND_MAX_GAP_MS = 20 * 60 * 1000;

async function settleUnlessUnauthorized<T>(promise: Promise<T>): Promise<T | null> {
    try {
        return await promise;
    } catch (err) {
        if (err instanceof ApiError && err.status === 401) throw err;
        return null;
    }
}

export function Dashboard({ refreshIntervalMs = 15000 }: DashboardProps) {
    const { stationId = '' } = useParams<{ stationId: string }>();
    const { token, userRole, isAuthenticated, isAuthLoading, logout } = useAuth();

    const [stationName, setStationName] = useState('');
    const [current, setCurrent] = useState<DashboardCurrentResponse | null>(null);
    const [config, setConfig] = useState<DeviceConfig | null>(null);
    const [recentSeries, setRecentSeries] = useState<TelemetryPoint[]>([]);
    const [matchedStationStatus, setMatchedStationStatus] =
        useState<ConnectionStatus | null>(null);
    const [matchedStationBattery, setMatchedStationBattery] = useState<number | null>(
        null
    );
    const [loading, setLoading] = useState(true);
    const [noTelemetryYet, setNoTelemetryYet] = useState(false);
    const [sessionExpired, setSessionExpired] = useState(false);
    const [error, setError] = useState<string | null>(null);
    const [toast, setToast] = useState<string | null>(null);
    const toastTimerRef = useRef<number | null>(null);
    const configStampRef = useRef(0);

    const expireSession = useCallback(() => {
        setSessionExpired(true);
        setCurrent(null);
        setConfig(null);
        setRecentSeries([]);
        setMatchedStationStatus(null);
        setMatchedStationBattery(null);
        setLoading(true);
        logout();
    }, [logout]);

    const showToast = (message: string) => {
        if (toastTimerRef.current !== null) {
            window.clearTimeout(toastTimerRef.current);
        }
        setToast(message);
        toastTimerRef.current = window.setTimeout(() => {
            setToast(null);
            toastTimerRef.current = null;
        }, 3500);
    };

    useEffect(() => {
        return () => {
            if (toastTimerRef.current !== null) {
                window.clearTimeout(toastTimerRef.current);
            }
        };
    }, []);

    useEffect(() => {
        if (isAuthLoading || sessionExpired || !token || !stationId) return;

        let cancelled = false;
        let initialCurrent = true;

        const loadCurrent = async () => {
            const isInitial = initialCurrent;
            initialCurrent = false;
            if (isInitial) setLoading(true);

            try {
                const currentRes = await api.getCurrentDashboard(token, stationId);
                if (cancelled) return;
                setCurrent(currentRes);
                setNoTelemetryYet(false);
                setError(null);
            } catch (err) {
                if (cancelled) return;
                if (err instanceof ApiError && err.status === 401) {
                    expireSession();
                    return;
                }
                if (err instanceof ApiError && err.code === 'telemetryNotFound') {
                    setCurrent(null);
                    setNoTelemetryYet(true);
                    setError(null);
                    return;
                }
                setError(
                    err instanceof Error
                        ? err.message
                        : 'Nepodařilo se načíst aktuální stav stanice.'
                );
            } finally {
                if (isInitial && !cancelled) setLoading(false);
            }
        };

        const loadSlow = async () => {
            const stamp = configStampRef.current;
            try {
                const [stationsRes, configRes, historyRes] = await Promise.all([
                    settleUnlessUnauthorized(api.getStations(token)),
                    settleUnlessUnauthorized(api.getDeviceConfig(token, stationId)),
                    settleUnlessUnauthorized(
                        api.getTelemetryHistory(token, stationId, '24h')
                    ),
                ]);
                if (cancelled) return;

                if (stationsRes) {
                    const matched = stationsRes.stations.find((s) => s.id === stationId);
                    if (matched) {
                        setStationName(matched.name);
                        setMatchedStationStatus(matched.status);
                        setMatchedStationBattery(matched.batteryPct ?? null);
                    }
                }
                if (configRes && stamp === configStampRef.current) {
                    setConfig(configRes);
                }
                if (historyRes) setRecentSeries(historyRes.series);
            } catch (err) {
                if (cancelled) return;
                if (err instanceof ApiError && err.status === 401) {
                    expireSession();
                }
            }
        };

        void loadCurrent();
        void loadSlow();

        const currentId = window.setInterval(() => {
            void loadCurrent();
        }, refreshIntervalMs);
        const slowId = window.setInterval(() => {
            void loadSlow();
        }, SLOW_REFRESH_MS);

        return () => {
            cancelled = true;
            window.clearInterval(currentId);
            window.clearInterval(slowId);
        };
    }, [
        isAuthLoading,
        sessionExpired,
        token,
        stationId,
        refreshIntervalMs,
        expireSession,
    ]);

    const handleModeChange = async (mode: OperatingMode) => {
        if (!token || !stationId) return;
        setError(null);
        try {
            await api.sendControlAction(token, {
                stationId,
                action: 'SET_MODE',
                payload: { mode },
            });
            configStampRef.current += 1;
            const stamp = configStampRef.current;
            setConfig((prev) => (prev ? { ...prev, operatingMode: mode } : prev));
            try {
                const fresh = await api.getDeviceConfig(token, stationId);
                if (stamp === configStampRef.current) setConfig(fresh);
            } catch (refreshErr) {
                if (refreshErr instanceof ApiError && refreshErr.status === 401) {
                    expireSession();
                    return;
                }
            }
            showToast(`Příkaz pro přepnutí režimu na ${mode} byl zařazen.`);
        } catch (err) {
            if (err instanceof ApiError && err.status === 401) {
                expireSession();
                return;
            }
            setError(err instanceof Error ? err.message : 'Změna režimu selhala.');
        }
    };

    const handleTestAction = async (action: 'TEST_LED' | 'TEST_BUZZER') => {
        if (!token || !stationId) return;
        setError(null);
        try {
            await api.sendControlAction(token, { stationId, action });
            showToast(
                action === 'TEST_LED'
                    ? 'Test RGB LED byl odeslán stanici.'
                    : 'Test bzučáku byl odeslán stanici.'
            );
        } catch (err) {
            if (err instanceof ApiError && err.status === 401) {
                expireSession();
                return;
            }
            setError(err instanceof Error ? err.message : 'Odeslání testu selhalo.');
        }
    };

    const getSparklineAndTrend = (key: MetricKey) => {
        const points = recentSeries.filter((point) => {
            const value = point[key];
            return typeof value === 'number' && Number.isFinite(value);
        });
        const values = points.flatMap((point) => {
            const value = point[key];
            return typeof value === 'number' ? [value] : [];
        });
        const sparkline1h = values.slice(-6);
        if (points.length < 2) return { sparkline1h, trend15m: null };

        const previous = points[points.length - 2];
        const latest = points[points.length - 1];
        const previousValue = previous[key];
        const latestValue = latest[key];
        const gap =
            new Date(latest.timestamp).getTime() - new Date(previous.timestamp).getTime();
        if (
            typeof previousValue !== 'number' ||
            typeof latestValue !== 'number' ||
            !Number.isFinite(gap) ||
            gap > TREND_MAX_GAP_MS
        ) {
            return { sparkline1h, trend15m: null };
        }
        return { sparkline1h, trend15m: latestValue - previousValue };
    };

    const activeMode = config?.operatingMode ?? current?.mode ?? 'StandardOffice';
    const connectionStatus =
        current?.connectionStatus ?? matchedStationStatus ?? 'OFFLINE';
    const batteryPct = current?.batteryPct ?? matchedStationBattery ?? null;
    const showOfflineBanner =
        current?.connectionStatus === 'OFFLINE' ||
        (current === null && matchedStationStatus === 'OFFLINE');
    const canControl = isAuthenticated && !sessionExpired;

    if (isAuthLoading) {
        return (
            <div className="min-h-screen bg-slate-50">
                <div className="h-16 animate-pulse border-b border-slate-800 bg-slate-900" />
                <main className="mx-auto max-w-7xl space-y-4 px-4 py-6 sm:px-6">
                    <div className="grid gap-4 lg:grid-cols-3">
                        {[0, 1, 2].map((n) => (
                            <div
                                key={n}
                                className="h-40 animate-pulse rounded-2xl border border-slate-200 bg-white"
                            />
                        ))}
                    </div>
                    <div className="grid gap-4 sm:grid-cols-2 lg:grid-cols-4">
                        {[0, 1, 2, 3].map((n) => (
                            <div
                                key={n}
                                className="h-36 animate-pulse rounded-2xl border border-slate-200 bg-white"
                            />
                        ))}
                    </div>
                </main>
            </div>
        );
    }

    return (
        <div className="min-h-screen bg-slate-50">
            <AppHeader
                stationId={stationId}
                stationName={stationName}
                connectionStatus={connectionStatus}
                operatingMode={activeMode}
                liveMode={current?.mode ?? null}
                batteryPct={batteryPct}
                userRole={userRole}
                onModeChange={canControl ? handleModeChange : undefined}
                onTestAction={canControl ? handleTestAction : undefined}
            />

            <main className="mx-auto max-w-7xl space-y-6 px-4 py-6 sm:px-6">
                {!isAuthenticated || sessionExpired ? (
                    <LoginForm
                        message={sessionExpired ? SESSION_EXPIRED_MESSAGE : undefined}
                        onSuccess={() => setSessionExpired(false)}
                    />
                ) : (
                    <>
                        {toast && (
                            <div className="flex items-center gap-2 rounded-xl border border-emerald-200 bg-emerald-50 px-4 py-3 text-sm font-medium text-emerald-800">
                                <CheckCircle2 className="h-4 w-4 text-emerald-600" />
                                {toast}
                            </div>
                        )}

                        {error && (
                            <div className="flex items-center gap-2 rounded-xl border border-rose-200 bg-rose-50 px-4 py-3 text-sm text-rose-700">
                                <AlertTriangle className="h-4 w-4 shrink-0" />
                                {error}
                            </div>
                        )}

                        {showOfflineBanner && (
                            <div className="flex items-center gap-2.5 rounded-xl border border-amber-200 bg-amber-50 px-4 py-3 text-sm text-amber-900">
                                <WifiOff className="h-4 w-4 shrink-0 text-amber-600" />
                                <span>
                                    Stanice je aktuálně <strong>OFFLINE</strong>.
                                    {current?.lastUpdate && (
                                        <>
                                            {' '}
                                            Poslední data dorazila{' '}
                                            <strong>
                                                {new Date(current.lastUpdate).toLocaleString('cs-CZ')}
                                            </strong>
                                            .
                                        </>
                                    )}
                                </span>
                            </div>
                        )}

                        {noTelemetryYet && !loading && (
                            <div className="rounded-xl border border-slate-200 bg-white px-5 py-6 text-center text-sm text-slate-600">
                                Tato stanice zatím neodeslala žádný telemetrický záznam. Spusť
                                fyzickou stanici nebo skript <code>scripts/fake-station.js</code>.
                            </div>
                        )}

                        <section className="grid gap-4 lg:grid-cols-3">
                            <ScoreGauge
                                title="Focus Readiness Score"
                                value={current?.scores.focusReadiness ?? null}
                                loading={loading}
                            />
                            <ScoreGauge
                                title="Health & Comfort Index"
                                value={current?.scores.healthComfort ?? null}
                                loading={loading}
                            />
                            <SmartInsightsPanel
                                insights={current?.insights ?? []}
                                lastUpdate={current?.lastUpdate ?? null}
                                loading={loading}
                            />
                        </section>

                        <section>
                            <h2 className="mb-3 text-sm font-semibold uppercase tracking-wider text-slate-500">
                                Aktuální měření senzorů
                            </h2>
                            <div className="grid gap-4 sm:grid-cols-2 lg:grid-cols-4">
                                {METRIC_LIST.map((meta) => {
                                    const reading = current?.metrics[meta.key];
                                    const { sparkline1h, trend15m } = getSparklineAndTrend(
                                        meta.key
                                    );
                                    const thresholds =
                                        meta.key === 'co2' && config
                                            ? {
                                                  warn: config.thresholds.co2Warn,
                                                  crit: config.thresholds.co2Crit,
                                              }
                                            : null;

                                    return (
                                        <SensorCard
                                            key={meta.key}
                                            metricKey={meta.key}
                                            label={meta.label}
                                            unit={meta.unit}
                                            value={reading?.value ?? null}
                                            state={reading?.state ?? 'IGNORED'}
                                            mask={config?.masks[meta.key] ?? 'ACTIVE'}
                                            trend15m={trend15m}
                                            sparkline1h={sparkline1h}
                                            thresholds={thresholds}
                                        />
                                    );
                                })}
                            </div>
                        </section>
                    </>
                )}
            </main>
        </div>
    );
}
