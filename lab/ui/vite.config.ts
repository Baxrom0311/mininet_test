import { defineConfig, type Plugin } from 'vite'
import react from '@vitejs/plugin-react'
import fs from 'node:fs'
import path from 'node:path'

/**
 * lucide-react barrel faylidan (`icons/index.js`) barcha 1500+ ikonkani
 * Vite build vaqtida parse qilishning oldini olish uchun faqat ishlatilayotgan
 * ikonkalarni to'g'ridan-to'g'ri `icons/<name>.js` ga yo'naltiradi.
 */
function lucideDirectImports(): Plugin {
  const entry = path.resolve(__dirname, 'node_modules/lucide-react/dist/esm/lucide-react.js')
  const iconMap = new Map<string, string>()
  if (fs.existsSync(entry)) {
    const src = fs.readFileSync(entry, 'utf8')
    const lineRe = /export\s*\{([^}]+)\}\s*from\s*'\.\/icons\/([^']+\.js)'/g
    let m: RegExpExecArray | null
    while ((m = lineRe.exec(src))) {
      const target = `lucide-react/dist/esm/icons/${m[2]}`
      for (const part of m[1].split(',')) {
        const asMatch = part.trim().match(/^default\s+as\s+(\w+)$/)
        if (asMatch) iconMap.set(asMatch[1], target)
      }
    }
  }
  const importRe = /import\s*\{([^}]+)\}\s*from\s*['"]lucide-react['"]\s*;?/g
  return {
    name: 'lucide-direct-imports',
    transform(code, id) {
      if (!iconMap.size || id.includes('node_modules') || !code.includes('lucide-react')) return null
      let changed = false
      const out = code.replace(importRe, (full, specList: string) => {
        const direct: string[] = []
        const fallback: string[] = []
        for (const raw of specList.split(',')) {
          const spec = raw.trim()
          if (!spec) continue
          const m = spec.match(/^(\w+)(?:\s+as\s+(\w+))?$/)
          const target = m && iconMap.get(m[1])
          if (target) {
            direct.push(`import ${m[2] || m[1]} from '${target}';`)
          } else {
            fallback.push(spec)
          }
        }
        if (!direct.length) return full
        changed = true
        if (fallback.length) direct.push(`import { ${fallback.join(', ')} } from 'lucide-react';`)
        return direct.join('\n')
      })
      return changed ? { code: out, map: null } : null
    },
  }
}

// Yig'ilgan UI lab/web-react ga tushadi — FastAPI uni "/" da beradi (Node.js foydalanuvchiga shart emas).
// Ishlab chiqish: `npm run dev` (5173) — /api va /ws backendga (8080) proksi qilinadi.
export default defineConfig({
  plugins: [react(), lucideDirectImports()],
  resolve: { alias: { '@': path.resolve(__dirname, 'src') } },
  build: {
    outDir: '../web-react',
    emptyOutDir: true,
    chunkSizeWarningLimit: 500,
    rollupOptions: {
      output: {
        manualChunks(id) {
          if (!id.includes('node_modules')) return
          if (id.includes('/@xterm/')) return 'xterm'
          if (id.includes('/@radix-ui/')) return 'radix-vendor'
          if (id.includes('/lucide-react/')) return 'icons'
          if (id.includes('/react/') || id.includes('/react-dom/') || id.includes('/scheduler/') || id.includes('/zustand/')) {
            return 'react-vendor'
          }
        },
      },
    },
  },
  server: {
    proxy: {
      '/api': 'http://127.0.0.1:8080',
      '/ws': { target: 'ws://127.0.0.1:8080', ws: true },
    },
  },
})
