import { useState, type FormEvent } from 'react';
import { Loader2, LogIn, ShieldCheck, User } from 'lucide-react';
import { ApiError } from '../api/client';
import { useAuth } from '../context/AuthContext';

interface LoginFormProps {
    message?: string;
    onSuccess?: () => void;
}

function describeLoginError(err: unknown): string {
    if (err instanceof ApiError) {
        if (err.status === 401) return 'Neplatný e-mail nebo heslo.';
        if (err.status === 429) return 'Příliš mnoho pokusů. Zkuste to prosím za chvíli.';
        return err.message;
    }
    return 'Přihlášení se nezdařilo. Zkuste to prosím znovu.';
}

export function LoginForm({ message, onSuccess }: LoginFormProps) {
    const { login } = useAuth();
    const [email, setEmail] = useState('');
    const [password, setPassword] = useState('');
    const [error, setError] = useState<string | null>(null);
    const [loading, setLoading] = useState(false);

    const submitLogin = async (nextEmail: string, nextPassword: string) => {
        setError(null);
        setLoading(true);
        try {
            await login(nextEmail.trim(), nextPassword);
            onSuccess?.();
        } catch (err) {
            setError(describeLoginError(err));
        } finally {
            setLoading(false);
        }
    };

    const handleSubmit = (e: FormEvent) => {
        e.preventDefault();
        if (loading) return;
        void submitLogin(email, password);
    };

    return (
        <div className="mx-auto w-full max-w-md rounded-2xl border border-slate-200 bg-white p-6 shadow-sm">
            <div className="mb-5 flex items-center gap-3">
                <div className="flex h-10 w-10 items-center justify-center rounded-xl bg-emerald-50 text-emerald-600">
                    <LogIn className="h-5 w-5" />
                </div>
                <div>
                    <h2 className="text-lg font-semibold text-slate-900">Přihlášení</h2>
                    <p className="text-sm text-slate-500">
                        Zadejte e-mail a heslo pro přístup do Atmodesq.
                    </p>
                </div>
            </div>

            {message && (
                <div className="mb-4 rounded-lg border border-amber-200 bg-amber-50 px-3 py-2 text-sm text-amber-800">
                    {message}
                </div>
            )}

            {error && (
                <div
                    role="alert"
                    className="mb-4 rounded-lg border border-rose-200 bg-rose-50 px-3 py-2 text-sm text-rose-700"
                >
                    {error}
                </div>
            )}

            <form onSubmit={handleSubmit} className="space-y-4">
                <div>
                    <label
                        htmlFor="login-email"
                        className="mb-1 block text-sm font-medium text-slate-700"
                    >
                        E-mail
                    </label>
                    <input
                        id="login-email"
                        type="email"
                        autoComplete="email"
                        value={email}
                        onChange={(e) => setEmail(e.target.value)}
                        placeholder="uzivatel@atmodesq.local"
                        disabled={loading}
                        required
                        className="w-full rounded-lg border border-slate-300 px-3 py-2 text-sm text-slate-900 focus:border-emerald-500 focus:outline-none focus:ring-2 focus:ring-emerald-500/20 disabled:cursor-not-allowed disabled:bg-slate-50"
                    />
                </div>

                <div>
                    <label
                        htmlFor="login-password"
                        className="mb-1 block text-sm font-medium text-slate-700"
                    >
                        Heslo
                    </label>
                    <input
                        id="login-password"
                        type="password"
                        autoComplete="current-password"
                        value={password}
                        onChange={(e) => setPassword(e.target.value)}
                        disabled={loading}
                        required
                        className="w-full rounded-lg border border-slate-300 px-3 py-2 text-sm text-slate-900 focus:border-emerald-500 focus:outline-none focus:ring-2 focus:ring-emerald-500/20 disabled:cursor-not-allowed disabled:bg-slate-50"
                    />
                </div>

                <button
                    type="submit"
                    disabled={loading}
                    className="inline-flex w-full items-center justify-center gap-2 rounded-lg bg-emerald-600 px-4 py-2.5 text-sm font-medium text-white transition hover:bg-emerald-700 disabled:cursor-not-allowed disabled:opacity-70"
                >
                    {loading && <Loader2 className="h-4 w-4 animate-spin" />}
                    {loading ? 'Přihlašování…' : 'Přihlásit se'}
                </button>
            </form>

            {import.meta.env.DEV && (
                <div className="mt-5 border-t border-slate-100 pt-4">
                    <p className="mb-2 text-xs font-medium uppercase tracking-wider text-slate-400">
                        Rychlé přihlášení (dev)
                    </p>
                    <div className="grid grid-cols-2 gap-2">
                        <button
                            type="button"
                            disabled={loading}
                            onClick={() =>
                                void submitLogin('admin@atmodesq.local', 'admin123')
                            }
                            className="inline-flex items-center justify-center gap-1.5 rounded-lg border border-slate-200 px-3 py-1.5 text-xs font-medium text-slate-700 hover:bg-slate-50 disabled:cursor-not-allowed disabled:opacity-60"
                        >
                            <ShieldCheck className="h-3.5 w-3.5" />
                            ADMIN
                        </button>
                        <button
                            type="button"
                            disabled={loading}
                            onClick={() =>
                                void submitLogin('user@atmodesq.local', 'user123')
                            }
                            className="inline-flex items-center justify-center gap-1.5 rounded-lg border border-slate-200 px-3 py-1.5 text-xs font-medium text-slate-700 hover:bg-slate-50 disabled:cursor-not-allowed disabled:opacity-60"
                        >
                            <User className="h-3.5 w-3.5" />
                            USER
                        </button>
                    </div>
                </div>
            )}
        </div>
    );
}
