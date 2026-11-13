import type { DeviceType } from '@/lib/types'

/** O'ziga xos qurilma ikonkalari (48x48, chiziqli, currentColor). */
export const ICON_PATHS: Record<DeviceType, string> = {
  host: '<rect x="7" y="9" width="34" height="23" rx="3.5"/><path d="M18 40h12M24 32v8"/><path d="M12 14h24" opacity=".45"/>',
  laptop: '<rect x="8" y="9" width="32" height="21" rx="2.5"/><rect x="12" y="13" width="24" height="13" rx="1" opacity=".4"/><circle cx="24" cy="11" r="0.9" fill="currentColor"/><path d="M18 30h12" opacity=".5"/><path d="M4 33h40l-3.5 7H7.5L4 33z"/><rect x="20" y="35" width="8" height="3.5" rx="0.6" opacity=".6"/>',
  workstation: '<rect x="10" y="5" width="28" height="38" rx="3.5"/><circle cx="31" cy="9.5" r="1.4" fill="currentColor"/><path d="M15 9.5h4M22 9.5h3" opacity=".5"/><rect x="15" y="14" width="18" height="3" rx="0.6" opacity=".5"/><rect x="15" y="19" width="18" height="3" rx="0.6" opacity=".5"/><circle cx="24" cy="32" r="7.5"/><circle cx="24" cy="32" r="2.8"/><path d="M24 24.5v15M16.5 32h15M18.7 26.7l10.6 10.6M18.7 37.3l10.6-10.6" opacity=".4"/><path d="M13 43v1.5M35 43v1.5"/>',
  tablet: '<rect x="8" y="6" width="32" height="36" rx="4"/><rect x="11" y="9" width="26" height="30" rx="2" opacity=".4"/><circle cx="24" cy="7.5" r="0.9" fill="currentColor" stroke="none"/><path d="M21 40h6" opacity=".6"/><path d="M14 15h12M14 19h8" opacity=".35"/>',
  server: '<rect x="12" y="5" width="24" height="38" rx="3.5"/><path d="M17 13h14M17 20h14M17 27h14"/><circle cx="19" cy="36" r="1.6" fill="currentColor"/><circle cx="25" cy="36" r="1.6" fill="currentColor"/>',
  iot: '<rect x="12" y="18" width="24" height="19" rx="3.5"/><path d="M24 18V10"/><circle cx="24" cy="8.5" r="1.6" fill="currentColor"/><path d="M18 10.5a8 8 0 0 1 12 0" opacity=".7"/><path d="M14 7a13.5 13.5 0 0 1 20 0" opacity=".45"/><circle cx="24" cy="28" r="4"/><circle cx="24" cy="28" r="1.4" fill="currentColor"/><circle cx="16.5" cy="22.5" r="1" fill="currentColor" opacity=".6"/><circle cx="31.5" cy="22.5" r="1" fill="currentColor" opacity=".6"/><path d="M18 37v4M30 37v4" opacity=".5"/>',
  ipphone: '<rect x="7" y="7" width="9" height="34" rx="4"/><path d="M7 16h9M7 32h9" opacity=".4"/><rect x="19" y="10" width="22" height="31" rx="3"/><rect x="22" y="13" width="16" height="11" rx="1.5"/><path d="M24 17h12M24 20h8" opacity=".5"/><circle cx="24.5" cy="28" r="1.1" fill="currentColor"/><circle cx="30" cy="28" r="1.1" fill="currentColor"/><circle cx="35.5" cy="28" r="1.1" fill="currentColor"/><circle cx="24.5" cy="32" r="1.1" fill="currentColor"/><circle cx="30" cy="32" r="1.1" fill="currentColor"/><circle cx="35.5" cy="32" r="1.1" fill="currentColor"/><circle cx="24.5" cy="36" r="1.1" fill="currentColor"/><circle cx="30" cy="36" r="1.1" fill="currentColor"/><circle cx="35.5" cy="36" r="1.1" fill="currentColor"/><path d="M11.5 41c0 3 4 3 6 0" opacity=".5"/><path d="M37 15v3M38.5 15v3" opacity=".4"/>',
  smartphone: '<rect x="13" y="5" width="22" height="38" rx="5"/><rect x="15.5" y="8.5" width="17" height="31" rx="2.5" opacity=".4"/><rect x="21" y="7" width="6" height="2" rx="1" fill="currentColor" stroke="none"/><path d="M20 40h8"/><path d="M12 14v4M12 20v4M36 16v6" opacity=".5"/>',
  switch: '<rect x="4" y="14" width="40" height="20" rx="5"/><path d="M12 21h18l-3-3M36 27H18l3 3"/><path d="M9 30h2M14 30h2" opacity=".5"/>',
  p4switch: '<rect x="12" y="12" width="24" height="24" rx="3"/><path d="M17 12V6M24 12V6M31 12V6M17 42v-6M24 42v-6M31 42v-6M12 17H6M12 24H6M12 31H6M42 17h-6M42 24h-6M42 31h-6"/><text x="24" y="28.5" text-anchor="middle" font-size="11" font-weight="800" fill="currentColor" stroke="none" font-family="system-ui">P4</text>',
  router: '<circle cx="24" cy="24" r="17"/><path d="M24 12v9m0 0-3-3m3 3 3-3M24 36v-9m0 0-3 3m3-3 3 3M12 24h9m0 0-3-3m3 3-3 3M36 24h-9m0 0 3-3m-3 3 3 3"/>',
  sdnrouter: '<path d="M24 5 40 14v20L24 43 8 34V14z"/><path d="M16 24h16m0 0-4-4m4 4-4 4M24 16v4M24 28v4"/><circle cx="24" cy="24" r="2" fill="currentColor"/>',
  wifiap: '<path d="M24 28v14M17 42h14"/><circle cx="24" cy="25" r="3" fill="currentColor"/><path d="M16.5 17.5a10.6 10.6 0 0 1 15 0M11.5 12.5a17.7 17.7 0 0 1 25 0M19.8 21.8a5 5 0 0 1 8.4 0"/>',
}

export const SERVER_ROLE_BADGES: Record<string, string> = {
  web: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><circle cx="34" cy="34" r="7.5" stroke="#38bdf8" stroke-width="1.5" fill="none"/><ellipse cx="34" cy="34" rx="3.5" ry="7.5" stroke="#38bdf8" stroke-width="1.2" fill="none"/><line x1="26.5" y1="34" x2="41.5" y2="34" stroke="#38bdf8" stroke-width="1.2"/>',
  dns: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><circle cx="32.5" cy="32.5" r="4.5" stroke="#a855f7" stroke-width="1.6" fill="none"/><line x1="36" y1="36" x2="41" y2="41" stroke="#a855f7" stroke-width="2.2" stroke-linecap="round"/>',
  dhcp: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><path d="M28.5 35a8 8 0 0 1 11 0" stroke="#10b981" stroke-width="1.6" stroke-linecap="round" fill="none"/><path d="M31 37.5a4.5 4.5 0 0 1 6 0" stroke="#10b981" stroke-width="1.6" stroke-linecap="round" fill="none"/><circle cx="34" cy="40.5" r="1.2" fill="#10b981"/>',
  syslog: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><rect x="29.5" y="28" width="9" height="12" rx="1.5" stroke="#f59e0b" stroke-width="1.4" fill="none"/><line x1="32" y1="31.5" x2="36" y2="31.5" stroke="#f59e0b" stroke-width="1.2"/><line x1="32" y1="34" x2="36" y2="34" stroke="#f59e0b" stroke-width="1.2"/><line x1="32" y1="36.5" x2="34.5" y2="36.5" stroke="#f59e0b" stroke-width="1.2"/>',
  ntp: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><circle cx="34" cy="34" r="6.5" stroke="#06b6d4" stroke-width="1.5" fill="none"/><polyline points="34 30.5 34 34 36.5 35.5" stroke="#06b6d4" stroke-width="1.4" stroke-linecap="round" fill="none"/>',
  tftp: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><rect x="28.5" y="30" width="11" height="9" rx="1.8" stroke="#ec4899" stroke-width="1.4" fill="none"/><line x1="28.5" y1="34.5" x2="39.5" y2="34.5" stroke="#ec4899" stroke-width="1.2"/><circle cx="31.5" cy="36.5" r="0.8" fill="#ec4899"/><path d="M34 26v3.5m-1.8-1.8 1.8 1.8 1.8-1.8" stroke="#ec4899" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round" fill="none"/>',
  aaa: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><path d="M34 27.5l5.5 2.2v3.8c0 3.2-2.8 5.8-5.5 6.8-2.7-1-5.5-3.6-5.5-6.8v-3.8l5.5-2.2z" stroke="#ef4444" stroke-width="1.5" fill="none"/>',
  mail: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><rect x="28" y="29.5" width="12" height="9" rx="1.5" stroke="#818cf8" stroke-width="1.4" fill="none"/><polyline points="28.5 30.5 34 34.5 39.5 30.5" stroke="#818cf8" stroke-width="1.3" stroke-linecap="round" fill="none"/>',
  multi: '<circle cx="34" cy="34" r="10.5" fill="hsl(var(--card))" stroke="currentColor" stroke-width="1.8"/><circle cx="34" cy="34" r="7" stroke="#3b82f6" stroke-width="1.4" fill="none"/><circle cx="34" cy="34" r="2" fill="#3b82f6"/><circle cx="34" cy="29.5" r="1" fill="#3b82f6"/><circle cx="34" cy="38.5" r="1" fill="#3b82f6"/><circle cx="29.5" cy="34" r="1" fill="#3b82f6"/><circle cx="38.5" cy="34" r="1" fill="#3b82f6"/>',
}

export function getServerIconHtml(role?: string): string {
  const badge = role && SERVER_ROLE_BADGES[role] ? SERVER_ROLE_BADGES[role] : ''
  return ICON_PATHS.server + badge
}

export function DeviceIcon({ type, role, size = 28, className }: { type: DeviceType | string; role?: string; size?: number; className?: string }) {
  let path = ICON_PATHS[type as DeviceType] || ICON_PATHS.host
  if (type === 'server' && role && SERVER_ROLE_BADGES[role]) {
    path = ICON_PATHS.server + SERVER_ROLE_BADGES[role]
  }
  return (
    <svg
      viewBox="0 0 48 48"
      width={size}
      height={size}
      fill="none"
      stroke="currentColor"
      strokeWidth={2.4}
      strokeLinecap="round"
      strokeLinejoin="round"
      className={className}
      dangerouslySetInnerHTML={{ __html: path }}
    />
  )
}
