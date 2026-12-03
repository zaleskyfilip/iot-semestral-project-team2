import {
    createContext,
    useCallback,
    useContext,
    useEffect,
    useState,
    type ReactNode,
} from 'react';
import { api } from '../api/client';
import type { UserRole } from '../types/atmodesq';

const STORAGE_KEY = 'atmodesq_jwt_token';

interface AuthContextValue {
    token: string;
    userEmail: string | null;
    userRole: UserRole;
    isAuthenticated: boolean;
    isAuthLoading: boolean;
    login: (email: string, password: string) => Promise<void>;
    logout: () => void;
}

const AuthContext = createContext<AuthContextValue | null>(null);

export function AuthProvider({ children }: { children: ReactNode }) {
    const [token, setToken] = useState<string>(
        () => localStorage.getItem(STORAGE_KEY) ?? ''
    );
    const [userEmail, setUserEmail] = useState<string | null>(null);
    const [userRole, setUserRole] = useState<UserRole>('USER');
    const [isAuthLoading, setIsAuthLoading] = useState<boolean>(
        () => Boolean(localStorage.getItem(STORAGE_KEY))
    );

    const logout = useCallback(() => {
        localStorage.removeItem(STORAGE_KEY);
        localStorage.removeItem('atmodesq_api_key');
        localStorage.removeItem('atmodesq_user_role');
        setToken('');
        setUserEmail(null);
        setUserRole('USER');
    }, []);

    useEffect(() => {
        localStorage.removeItem('atmodesq_api_key');
        localStorage.removeItem('atmodesq_user_role');

        const storedToken = localStorage.getItem(STORAGE_KEY);
        if (!storedToken) {
            setIsAuthLoading(false);
            return;
        }

        let active = true;
        setIsAuthLoading(true);

        api.getMe(storedToken)
            .then((me) => {
                if (!active) return;
                setToken(storedToken);
                setUserEmail(me.email);
                setUserRole(me.role);
            })
            .catch(() => {
                if (!active) return;
                logout();
            })
            .finally(() => {
                if (active) setIsAuthLoading(false);
            });

        return () => {
            active = false;
        };
    }, [logout]);

    const login = async (email: string, password: string) => {
        const res = await api.login({ email, password });
        localStorage.setItem(STORAGE_KEY, res.token);
        setToken(res.token);
        setUserEmail(res.user.email);
        setUserRole(res.user.role);
    };

    return (
        <AuthContext.Provider
            value={{
                token,
                userEmail,
                userRole,
                isAuthenticated: Boolean(token),
                isAuthLoading,
                login,
                logout,
            }}
        >
            {children}
        </AuthContext.Provider>
    );
}

export function useAuth() {
    const ctx = useContext(AuthContext);
    if (!ctx) {
        throw new Error('useAuth must be used inside AuthProvider');
    }
    return ctx;
}
