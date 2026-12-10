import assert from 'node:assert/strict'
import test from 'node:test'
import { api, formatApiError, readApiError } from '../.test-build/api.js'

test('formatApiError formats FastAPI 422 detail list with loc and msg', () => {
  const payload = {
    detail: [
      { loc: ['body', 'src'], msg: 'Field required', type: 'missing' },
      { loc: ['body', 'count'], msg: 'Input should be less than or equal to 100', type: 'less_than_equal' },
    ],
  }
  const msg = formatApiError(payload, 'HTTP 422')
  assert.equal(msg, 'src: Field required; count: Input should be less than or equal to 100')
  assert.ok(!msg.includes('[object Object]'))
})

test('formatApiError handles nested loc, root body loc, and missing loc', () => {
  assert.equal(
    formatApiError({ detail: [{ loc: ['body', 'devices', 0, 'ip'], msg: 'Invalid IP', type: 'value_error' }] }),
    'devices.0.ip: Invalid IP',
  )
  assert.equal(
    formatApiError({ detail: [{ loc: ['body'], msg: 'JSON decode error', type: 'json_invalid' }] }),
    'JSON decode error',
  )
  assert.equal(
    formatApiError({ detail: [{ msg: 'Malformed payload', type: 'value_error' }] }),
    'Malformed payload',
  )
})

test('formatApiError handles string detail, error field, and nested objects without [object Object]', () => {
  assert.equal(formatApiError({ detail: 'Loyiha topilmadi' }, 'HTTP 404'), 'Loyiha topilmadi')
  assert.equal(formatApiError({ error: 'Ruxsat rad etildi' }, 'HTTP 403'), 'Ruxsat rad etildi')
  assert.equal(formatApiError({ detail: { message: 'Band port', code: 409 } }, 'HTTP 409'), 'Band port')

  const opaque = formatApiError({ detail: { code: 'E_CONFLICT', port: 80 } }, 'HTTP 409')
  assert.ok(!opaque.includes('[object Object]'))
  assert.ok(opaque.includes('E_CONFLICT'))
})

test('formatApiError never returns empty string or [object Object] on degenerate inputs', () => {
  const cases = [
    null,
    undefined,
    '',
    '   ',
    '[object Object]',
    {},
    [],
    { detail: [] },
    { detail: {} },
    { detail: '' },
    { detail: '   ' },
    { error: [] },
    new Error(''),
    new Error('[object Object]'),
    new Error('   '),
  ]
  for (const input of cases) {
    const out = formatApiError(input, 'HTTP 422')
    assert.equal(typeof out, 'string')
    assert.ok(out.trim().length > 0, `Expected non-empty output for ${String(input)}`)
    assert.ok(!out.includes('[object Object]'), `Unexpected [object Object] for ${String(input)}`)
  }
  assert.equal(formatApiError({ error: [], detail: 'Haqiqiy xato' }, 'HTTP 422'), 'Haqiqiy xato')
})

test('readApiError extracts FastAPI 422, plain text, and empty bodies safely', async () => {
  const r422 = new Response(
    JSON.stringify({ detail: [{ loc: ['query', 'limit'], msg: 'Input should be >= 1', type: 'greater_than_equal' }] }),
    { status: 422, headers: { 'Content-Type': 'application/json' } },
  )
  assert.equal(await readApiError(r422, 'HTTP 422'), 'limit: Input should be >= 1')

  const rStr = new Response(JSON.stringify({ detail: 'Noto‘g‘ri parametr' }), {
    status: 422,
    headers: { 'Content-Type': 'application/json' },
  })
  assert.equal(await readApiError(rStr), 'Noto‘g‘ri parametr')

  const rText = new Response('Gateway timeout', { status: 504 })
  assert.equal(await readApiError(rText), 'Gateway timeout')

  const rHtml = new Response('<html><body>502 Bad Gateway</body></html>', { status: 502 })
  assert.equal(await readApiError(rHtml), 'HTTP 502')

  const rEmpty = new Response('', { status: 422 })
  assert.equal(await readApiError(rEmpty, 'Saqlash xatosi'), 'Saqlash xatosi')
})

test('api client throws formatted error message on HTTP 422 responses', async () => {
  const originalFetch = globalThis.fetch
  try {
    globalThis.fetch = async () =>
      new Response(
        JSON.stringify({
          detail: [{ loc: ['body', 'dst'], msg: 'Field required', type: 'missing' }],
        }),
        { status: 422, headers: { 'Content-Type': 'application/json' } },
      )

    await assert.rejects(
      () => api.post('/api/net/ping', { src: 'h1' }),
      (err) => {
        assert.ok(err instanceof Error)
        assert.equal(err.message, 'dst: Field required')
        assert.ok(!err.message.includes('[object Object]'))
        return true
      },
    )

    globalThis.fetch = async () =>
      new Response(JSON.stringify({ detail: [] }), {
        status: 422,
        headers: { 'Content-Type': 'application/json' },
      })

    await assert.rejects(
      () => api.get('/api/runs/demo'),
      (err) => {
        assert.ok(err instanceof Error)
        assert.equal(err.message, 'HTTP 422')
        return true
      },
    )
  } finally {
    globalThis.fetch = originalFetch
  }
})
