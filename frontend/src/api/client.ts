import type {
    AuthMeResponse,
    ControlActionPayload,
    ControlActionResponse,
    DashboardCurrentResponse,
    DeviceConfig,
    LoginPayload,
    LoginResponse,
    StationsResponse,
    TelemetryHistoryResponse,
    TimeRange,
    UpdateConfigPayload,
    UpdateConfigResponse,
} from '../types/atmodesq';

const API_BASE = import.meta.env.VITE_API_URL ?? '/api/v1';

export class ApiError extends Error {
    status: number;
    code: string;
    details?: unknown;

    constructor(status: number, code: string, message: string, details?: unknown) {
        super(message);
        this.name = 'ApiError';
        this.status = status;
        this.code = code;
        this.details = details;
    }
}

async function request<T>(
    path: string,
    token: string,
    init: RequestInit = {}
): Promise<T> {
    const headers = new Headers(init.headers);
    if (token) {
        headers.set('Authorization', `Bearer ${token}`);
    }
    if (init.body && !headers.has('Content-Type')) {
        headers.set('Content-Type', 'application/json');
    }

    const res = await fetch(`${API_BASE}${path}`, {
        ...init,
        headers,
    });

    const data = await res.json().catch(() => null);

    if (!res.ok) {
        const code = data?.error?.code ?? 'httpError';
        const message = data?.error?.message ?? `Request failed (${res.status})`;
        throw new ApiError(res.status, code, message, data?.error?.details);
    }

    return data as T;
}

export const api = {
    login(payload: LoginPayload) {
        return request<LoginResponse>('/auth/login', '', {
            method: 'POST',
            body: JSON.stringify(payload),
        });
    },

    getMe(token: string) {
        return request<AuthMeResponse>('/auth/me', token);
    },

    getStations(token: string) {
        return request<StationsResponse>('/stations', token);
    },

    getCurrentDashboard(token: string, stationId: string) {
        const params = new URLSearchParams({ stationId });
        return request<DashboardCurrentResponse>(
            `/dashboard/current?${params.toString()}`,
            token
        );
    },

    getTelemetryHistory(token: string, stationId: string, range: TimeRange) {
        const params = new URLSearchParams({ stationId, range });
        return request<TelemetryHistoryResponse>(
            `/telemetry/history?${params.toString()}`,
            token
        );
    },

    getDeviceConfig(token: string, stationId: string) {
        const params = new URLSearchParams({ stationId });
        return request<DeviceConfig>(`/config?${params.toString()}`, token);
    },

    updateDeviceConfig(token: string, payload: UpdateConfigPayload) {
        return request<UpdateConfigResponse>('/config', token, {
            method: 'PUT',
            body: JSON.stringify(payload),
        });
    },

    sendControlAction(token: string, payload: ControlActionPayload) {
        return request<ControlActionResponse>('/control/action', token, {
            method: 'POST',
            body: JSON.stringify(payload),
        });
    },
};