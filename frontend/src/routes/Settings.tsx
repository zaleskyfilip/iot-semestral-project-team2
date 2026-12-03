import { useCallback, useEffect, useState } from 'react';
import { Link, useParams } from 'react-router-dom';
import {
    AlertTriangle,
    Bell,
    CheckCircle2,
    Lightbulb,
    ShieldAlert,
    Timer,
} from 'lucide-react';
import { ApiError, api } from '../api/client';
import { AppHeader } from '../components/AppHeader';
import { ConfigForm, type SyncStatus } from '../components/ConfigForm';
import { LoginForm } from '../components/LoginForm';
import { useAuth } from '../context/AuthContext';
import type {
    ConnectionStatus,
    DeviceConfig,
    UpdateConfigPayload,
} from '../types/atmodesq';

const SESSION_EXPIRED_MESSAGE =
    'Přihlášení vypršelo. Přihlaste se prosím znovu.';
const SYNC_POLL_MS = 5000;

interface SyncInfo {
    configVersion: number;
    confirmedConfigVersion: number;
    serviceModeUntil: string | null;
}

function toSyncInfo(config: DeviceConfig): SyncInfo {
    return {
        configVersion: config.configVersion,
        confirmedConfigVersion: config.confirmedConfigVersion,
        serviceModeUntil: config.serviceModeUntil,
    };
}

function mergeSyncInfo(prev: SyncInfo | null, next: SyncInfo): SyncInfo {
    if (!prev) return next;
    if (next.configVersion > prev.configVersion) return next;
    if (next.configVersion < prev.configVersion) return prev;
    if (next.confirmedConfigVersion < prev.confirmedConfigVersion) return prev;
    return next;
}

function syncStatusFrom(info: SyncInfo | null): SyncStatus {
    if (!info) return 'IDLE';
    return info.confirmedConfigVersion >= info.configVersion
        ? 'CONFIRMED'
        : 'PENDING_STATION';
}

function formatDemoUntil(iso: string | null): string | null {
    if (!iso) return null;
    const until = new Date(iso);
    const time = until.getTime();
    if (Number.isNaN(time) || time <= Date.now()) return null;
    const hours = String(until.getHours()).padStart(2, '0');
    const minutes = String(until.getMinutes()).padStart(2, '0');
    return `${hours}:${minutes}`;
}

function SettingsSkeleton() {
    return (
        <div className="space-y-4">
            <div className="h-24 animate-pulse rounded-2xl border border-slate-200 bg-white" />
            <div className="grid gap-6 lg:grid-cols-3">
                <div className="h-80 animate-pulse rounded-2xl border border-slate-200 bg-white" />
                <div className="h-80 animate-pulse rounded-2xl border border-slate-200 bg-white" />
                <div className="h-80 animate-pulse rounded-2xl border border-slate-200 bg-white" />
            </div>
        </div>
    );
}

export function Settings() {
    const { stationId = '' } = useParams<{ stationId: string }>();
    const { token, userRole, isAuthenticated, isAuthLoading, logout } = useAuth();

    const [stationName, setStationName] = useState('');
    const [connectionStatus, setConnectionStatus] =
        useState<ConnectionStatus | null>(null);
    const [initialConfig, setInitialConfig] = useState<DeviceConfig | null>(null);
    const [syncInfo, setSyncInfo] = useState<SyncInfo | null>(null);
    const [loading, setLoading] = useState(true);
    const [isSaving, setIsSaving] = useState(false);
    const [isTesting, setIsTesting] = useState(false);
    const [hasSyncError, setHasSyncError] = useState(false);
    const [sessionExpired, setSessionExpired] = useState(false);
    const [forbidden, setForbidden] = useState(false);
    const [error, setError] = useState<string | null>(null);
    const [actionMessage, setActionMessage] = useState<string | null>(null);

    const applySyncInfo = useCallback((config: DeviceConfig) => {
        setSyncInfo((prev) => mergeSyncInfo(prev, toSyncInfo(config)));
    }, []);

    const loadConfig = useCallback(async () => {
        if (isAuthLoading || sessionExpired || !token || !stationId || userRole !== 'ADMIN') {
            return;
        }
        setLoading(true);
        setError(null);
        setForbidden(false);

        try {
            const [stationsResult, configResult] = await Promise.allSettled([
                api.getStations(token),
                api.getDeviceConfig(token, stationId),
            ]);

            if (
                stationsResult.status === 'rejected' &&
                stationsResult.reason instanceof ApiError &&
                stationsResult.reason.status === 401
            ) {
                setSessionExpired(true);
                logout();
                return;
            }
            if (
                configResult.status === 'rejected' &&
                configResult.reason instanceof ApiError &&
                configResult.reason.status === 401
            ) {
                setSessionExpired(true);
                logout();
                return;
            }

            if (stationsResult.status === 'fulfilled') {
                const matched = stationsResult.value.stations.find((s) => s.id === stationId);
                if (matched) {
                    setStationName(matched.name);
                    setConnectionStatus(matched.status);
                }
            }

            if (configResult.status === 'fulfilled') {
                setInitialConfig(configResult.value);
                applySyncInfo(configResult.value);
            } else if (configResult.reason instanceof ApiError && configResult.reason.status === 403) {
                setForbidden(true);
            } else {
                const reason = configResult.reason;
                setError(
                    reason instanceof Error
                        ? reason.message
                        : 'Nepodařilo se načíst konfiguraci stanice.'
                );
            }
        } finally {
            setLoading(false);
        }
    }, [isAuthLoading, sessionExpired, token, stationId, userRole, logout, applySyncInfo]);

    useEffect(() => {
        void loadConfig();
    }, [loadConfig]);

    useEffect(() => {
        if (
            isAuthLoading ||
            sessionExpired ||
            !token ||
            !stationId ||
            userRole !== 'ADMIN' ||
            forbidden
        ) {
            return;
        }

        let active = true;
        let inFlight = false;
        const id = window.setInterval(() => {
            if (inFlight) return;
            inFlight = true;
            void (async () => {
                try {
                    const fresh = await api.getDeviceConfig(token, stationId);
                    if (!active) return;
                    applySyncInfo(fresh);
                } catch (err) {
                    if (!active) return;
                    if (err instanceof ApiError && err.status === 401) {
                        setSessionExpired(true);
                        logout();
                    } else if (err instanceof ApiError && err.status === 403) {
                        setForbidden(true);
                    }
                } finally {
                    inFlight = false;
                }
            })();
        }, SYNC_POLL_MS);

        return () => {
            active = false;
            window.clearInterval(id);
        };
    }, [
        isAuthLoading,
        sessionExpired,
        token,
        stationId,
        userRole,
        forbidden,
        logout,
        applySyncInfo,
    ]);

    const effectiveStatus = connectionStatus ?? 'OFFLINE';
    const isOffline = effectiveStatus === 'OFFLINE';
    const syncStatus: SyncStatus = hasSyncError ? 'ERROR' : syncStatusFrom(syncInfo);
    const demoUntilLabel = formatDemoUntil(syncInfo?.serviceModeUntil ?? null);

    const handleSave = async (payload: UpdateConfigPayload) => {
        if (!token || !stationId) return;
        setIsSaving(true);
        setError(null);
        setHasSyncError(false);
        try {
            await api.updateDeviceConfig(token, payload);
            const updated = await api.getDeviceConfig(token, stationId);
            setInitialConfig(updated);
            applySyncInfo(updated);
        } catch (err) {
            if (err instanceof ApiError && err.status === 401) {
                setSessionExpired(true);
                logout();
                return;
            }
            setHasSyncError(true);
            if (err instanceof ApiError && err.status === 403) {
                setForbidden(true);
            } else {
                setError(
                    err instanceof Error ? err.message : 'Uložení konfigurace selhalo.'
                );
            }
        } finally {
            setIsSaving(false);
        }
    };

    const handleActuatorTest = async (action: 'TEST_LED' | 'TEST_BUZZER') => {
        if (!token || !stationId) return;
        setIsTesting(true);
        setError(null);
        setActionMessage(null);
        try {
            const res = await api.sendControlAction(token, { stationId, action });
            setActionMessage(
                action === 'TEST_LED'
                    ? `Příkaz Test LED zařazen (ID: ${res.commandId}).`
                    : `Příkaz Test bzučáku zařazen (ID: ${res.commandId}).`
            );
        } catch (err) {
            if (err instanceof ApiError && err.status === 401) {
                setSessionExpired(true);
                logout();
                return;
            }
            if (err instanceof ApiError && err.status === 403) {
                setForbidden(true);
                return;
            }
            setError(
                err instanceof Error ? err.message : 'Odeslání testovacího příkazu selhalo.'
            );
        } finally {
            setIsTesting(false);
        }
    };

    const handleEnableServiceMode = async () => {
        if (!token || !stationId || isOffline || isTesting) return;
        setIsTesting(true);
        setError(null);
        setActionMessage(null);
        try {
            const res = await api.sendControlAction(token, {
                stationId,
                action: 'ENABLE_SERVICE_MODE',
            });
            const fresh = await api.getDeviceConfig(token, stationId);
            applySyncInfo(fresh);
            setActionMessage(`Demo 60s mód byl zapnut (ID: ${res.commandId}).`);
        } catch (err) {
            if (err instanceof ApiError && err.status === 401) {
                setSessionExpired(true);
                logout();
                return;
            }
            if (err instanceof ApiError && err.status === 403) {
                setForbidden(true);
                return;
            }
            setError(
                err instanceof Error ? err.message : 'Zapnutí demo režimu selhalo.'
            );
        } finally {
            setIsTesting(false);
        }
    };

    if (isAuthLoading) {
        return (
            <div className="min-h-screen bg-slate-50">
                <div className="h-16 animate-pulse border-b border-slate-800 bg-slate-900" />
                <main className="mx-auto max-w-7xl px-4 py-6 sm:px-6">
                    <SettingsSkeleton />
                </main>
            </div>
        );
    }

    return (
        <div className="min-h-screen bg-slate-50">
            <AppHeader
                stationId={stationId}
                stationName={stationName}
                connectionStatus={effectiveStatus}
                operatingMode={initialConfig?.operatingMode ?? 'StandardOffice'}
                userRole={userRole}
            />

            <main className="mx-auto max-w-7xl space-y-6 px-4 py-6 sm:px-6">
                {!isAuthenticated || sessionExpired ? (
                    <LoginForm
                        message={sessionExpired ? SESSION_EXPIRED_MESSAGE : undefined}
                        onSuccess={() => setSessionExpired(false)}
                    />
                ) : userRole !== 'ADMIN' || forbidden ? (
                    <div className="mx-auto max-w-lg rounded-2xl border border-rose-200 bg-white p-8 text-center shadow-sm">
                        <ShieldAlert className="mx-auto mb-3 h-10 w-10 text-rose-500" />
                        <h1 className="text-xl font-bold text-slate-900">
                            Přístup odepřen (403)
                        </h1>
                        <p className="mt-2 text-sm text-slate-600">
                            Nastavení stanice, prahové meze a testy aktuátorů může upravovat
                            pouze profil <strong>ADMIN</strong>.
                        </p>
                        <Link
                            to={`/dashboard/${stationId}`}
                            className="mt-5 inline-flex rounded-xl bg-emerald-600 px-4 py-2 text-sm font-semibold text-white hover:bg-emerald-700"
                        >
                            Zpět na Dashboard
                        </Link>
                    </div>
                ) : (
                    <>
                        <div>
                            <h1 className="text-2xl font-bold text-slate-900">
                                Nastavení a rozvrh
                            </h1>
                            <p className="text-sm text-slate-500">
                                Vzdálená konfigurace provozního režimu, maskování senzorů, prahů
                                a denního rozvrhu.
                            </p>
                        </div>

                        {error && (
                            <div className="flex items-center gap-2 rounded-xl border border-rose-200 bg-rose-50 px-4 py-3 text-sm text-rose-700">
                                <AlertTriangle className="h-4 w-4 shrink-0" />
                                {error}
                            </div>
                        )}

                        {loading || !initialConfig ? (
                            <SettingsSkeleton />
                        ) : (
                            <>
                                <ConfigForm
                                    key={initialConfig.configVersion}
                                    initialConfig={initialConfig}
                                    isSaving={isSaving}
                                    syncStatus={syncStatus}
                                    onSubmit={handleSave}
                                />

                                <section className="rounded-2xl border border-slate-200 bg-white p-5 shadow-sm">
                                    <div className="flex flex-wrap items-center justify-between gap-4">
                                        <div>
                                            <h2 className="text-base font-semibold text-slate-900">
                                                Test aktuátorů stanice
                                            </h2>
                                            <p className="text-xs text-slate-500">
                                                Ověř funkčnost lokální RGB LED diody a bzučáku, nebo
                                                zapni Demo 60s mód.
                                                {isOffline &&
                                                    ' (Stanice je OFFLINE — testy jsou dočasně zakázány.)'}
                                            </p>
                                            {demoUntilLabel && (
                                                <p className="mt-2">
                                                    <span className="inline-flex items-center gap-1.5 rounded-full bg-amber-50 px-2.5 py-1 text-xs font-semibold text-amber-800 ring-1 ring-amber-200">
                                                        <Timer className="h-3.5 w-3.5" />
                                                        Demo 60s aktivní do {demoUntilLabel}
                                                    </span>
                                                </p>
                                            )}
                                        </div>

                                        <div className="flex flex-wrap items-center gap-2">
                                            <button
                                                type="button"
                                                disabled={isOffline || isTesting}
                                                onClick={() => void handleActuatorTest('TEST_LED')}
                                                className="inline-flex items-center gap-2 rounded-xl border border-slate-300 bg-white px-4 py-2 text-sm font-medium text-slate-800 transition hover:bg-slate-50 disabled:cursor-not-allowed disabled:opacity-50"
                                            >
                                                <Lightbulb className="h-4 w-4 text-amber-500" />
                                                Test LED
                                            </button>
                                            <button
                                                type="button"
                                                disabled={isOffline || isTesting}
                                                onClick={() => void handleActuatorTest('TEST_BUZZER')}
                                                className="inline-flex items-center gap-2 rounded-xl border border-slate-300 bg-white px-4 py-2 text-sm font-medium text-slate-800 transition hover:bg-slate-50 disabled:cursor-not-allowed disabled:opacity-50"
                                            >
                                                <Bell className="h-4 w-4 text-sky-500" />
                                                Test bzučáku
                                            </button>
                                            <button
                                                type="button"
                                                disabled={isOffline || isTesting}
                                                onClick={() => void handleEnableServiceMode()}
                                                className="inline-flex items-center gap-2 rounded-xl border border-amber-300 bg-amber-50 px-4 py-2 text-sm font-medium text-amber-900 transition hover:bg-amber-100 disabled:cursor-not-allowed disabled:opacity-50"
                                            >
                                                <Timer className="h-4 w-4" />
                                                Demo 60s mód
                                            </button>
                                        </div>
                                    </div>

                                    {actionMessage && (
                                        <div className="mt-4 flex items-center gap-2 rounded-xl border border-emerald-200 bg-emerald-50 px-3.5 py-2.5 text-xs font-medium text-emerald-800">
                                            <CheckCircle2 className="h-4 w-4 text-emerald-600" />
                                            {actionMessage}
                                        </div>
                                    )}
                                </section>
                            </>
                        )}
                    </>
                )}
            </main>
        </div>
    );
}
