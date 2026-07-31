<script setup lang="ts">
import { ref, computed, onMounted, onUnmounted, watch } from 'vue'

interface Settings {
  basic: Record<string, string>
  lalt: Record<string, string>
}

interface ActionDef {
  id: string
  name: string
  group: 'basic' | 'lalt'
}

interface NavItem {
  id: string
  label: string
  children?: NavItem[]
}

interface GestureRule {
  id: number
  gesture: string
  action: string
  enabled: boolean
}

// 手势方向选项（与主程序 DetectGestureDirection 返回值一致）
const GESTURE_OPTIONS: { value: string, icon: string, label: string }[] = [
  { value: '上',   icon: '↑',  label: '上' },
  { value: '下',   icon: '↓',  label: '下' },
  { value: '左',   icon: '←',  label: '左' },
  { value: '右',   icon: '→',  label: '右' },
  { value: '左上', icon: '↖',  label: '左上' },
  { value: '右上', icon: '↗',  label: '右上' },
  { value: '左下', icon: '↙',  label: '左下' },
  { value: '右下', icon: '↘',  label: '右下' },
]

// 手势动作选项（与主程序 ExecuteGestureAction 的 action id 一致）
const GESTURE_ACTION_OPTIONS: { value: string, label: string }[] = [
  { value: 'copy',          label: '复制 (Ctrl+C)' },
  { value: 'paste',         label: '粘贴 (Ctrl+V)' },
  { value: 'cut',           label: '剪切 (Ctrl+X)' },
  { value: 'back',          label: '后退 (Alt+←)' },
  { value: 'forward',       label: '前进 (Alt+→)' },
  { value: 'close',         label: '关闭窗口 (Alt+F4)' },
  { value: 'close_similar', label: '关闭相似窗口' },
  { value: 'minimize',      label: '最小化窗口' },
  { value: 'maximize',      label: '最大化/还原' },
  { value: 'esc',           label: '发送 Esc' },
]

function gestureIcon(v: string): string {
  return GESTURE_OPTIONS.find(o => o.value === v)?.icon ?? '?'
}


const navItems: NavItem[] = [
  { id: 'global', label: '全局设置', children: [
    { id: 'general-settings', label: '常规设置' },
  ]},
  { id: 'mouse-gesture', label: '鼠标手势', children: [
    { id: 'basic-settings', label: '基础设置' },
    { id: 'gesture-manager', label: '轨迹管理' },
    { id: 'global-rules', label: '全局规则' },
    { id: 'app-rules', label: '应用规则' },
    { id: 'global-block', label: '全局屏蔽' },
  ]},
  { id: 'capslock', label: 'CapsLock设置', children: [
    { id: 'action-library', label: '按键库' },
  ]},
  { id: 'tools', label: '实用工具', children: [
    { id: 'screen-edge', label: '屏幕边缘' },
  ]},
]

const expandedSections = ref<Set<string>>(new Set(['global']))
const activeNavId = ref('general-settings')

const languageOptions = ['自动（系统默认）', '简体中文', 'English']
const themeOptions = ['跟随系统', '浅色', '深色', '蓝色', '绿色', '紫色', '琥珀', '玫瑰', '午夜']
const selectedLanguage = ref(0)
const selectedTheme = ref(0)

// 主题切换逻辑
const systemThemeMedia = window.matchMedia('(prefers-color-scheme: dark)')
let systemThemeListener: ((e: MediaQueryListEvent) => void) | null = null

function applyTheme(themeIndex: number) {
  const root = document.documentElement
  // 移除所有主题类
  root.classList.remove('theme-light', 'theme-dark', 'theme-blue', 'theme-green', 'theme-purple', 'theme-amber', 'theme-rose', 'theme-midnight')

  // Clean up previous system theme listener to avoid leaks.
  if (systemThemeListener) {
    systemThemeMedia.removeEventListener('change', systemThemeListener)
    systemThemeListener = null
  }

  const applySystemTheme = (isDark: boolean) => {
    root.classList.add(isDark ? 'theme-dark' : 'theme-light')
  }

  if (themeIndex === 0) {
    // 跟随系统
    applySystemTheme(systemThemeMedia.matches)
    systemThemeListener = (e) => {
      if (selectedTheme.value === 0) {
        root.classList.remove('theme-light', 'theme-dark')
        applySystemTheme(e.matches)
      }
    }
    systemThemeMedia.addEventListener('change', systemThemeListener)
  } else if (themeIndex === 1) {
    root.classList.add('theme-light')
  } else if (themeIndex === 2) {
    root.classList.add('theme-dark')
  } else if (themeIndex === 3) {
    root.classList.add('theme-blue')
  } else if (themeIndex === 4) {
    root.classList.add('theme-green')
  } else if (themeIndex === 5) {
    root.classList.add('theme-purple')
  } else if (themeIndex === 6) {
    root.classList.add('theme-amber')
  } else if (themeIndex === 7) {
    root.classList.add('theme-rose')
  } else if (themeIndex === 8) {
    root.classList.add('theme-midnight')
  }
}

// 监听主题变化
watch(selectedTheme, (newVal) => {
  applyTheme(newVal)
})

const trailColor = ref('#008cff')
const successColor = ref('#06b6d4')
const lineWidth = ref(4)

// 手势规则：从后端加载（settings.json 持久化，主程序文件监听自动重载）
const gestureRules = ref<GestureRule[]>([])
let gestureNextId = 1
const gesturesLoading = ref(true)
const gesturesSaving = ref(false)
let gesturesSaveTimer: ReturnType<typeof setTimeout> | null = null

const presetGestures = [
  { icon: '↑', label: '上' }, { icon: '↓', label: '下' }, { icon: '←', label: '左' }, { icon: '→', label: '右' },
  { icon: '↗', label: '右上' }, { icon: '↘', label: '右下' }, { icon: '↖', label: '左上' }, { icon: '↙', label: '左下' },
]

const blockList = ref<string[]>([])
const blockInput = ref('')

// 屏幕边缘功能：左/右边缘各自可配置动作
interface EdgeAction {
  id: string
  edge: 'left' | 'right'
  icon: string
  title: string
  desc: string
}

// 边缘可选动作列表
const EDGE_ACTION_OPTIONS: { value: string, label: string, icon: string, desc: string }[] = [
  { value: 'none',        label: '无操作',           icon: '∅',  desc: '此边缘不触发任何动作，滚轮照常传递给底层窗口' },
  { value: 'volume',      label: '音量大小',         icon: '🔊', desc: '滚轮上 → 音量增大，滚轮下 → 音量减小（系统媒体键）' },
  { value: 'brightness',  label: '屏幕亮度',         icon: '☀',  desc: '滚轮上 → 亮度增大，滚轮下 → 亮度减小（ACPI / DDC/CI / WMI 自动适配）' },
  { value: 'media_track', label: '上一曲 / 下一曲',  icon: '🎵', desc: '滚轮上 → 下一曲，滚轮下 → 上一曲（系统媒体键）' },
]

const edgeActions = ref<EdgeAction[]>([
  { id: 'left',  edge: 'left',  icon: '⬅', title: '左边缘动作', desc: '将鼠标移到屏幕最左侧时滚轮触发的动作' },
  { id: 'right', edge: 'right', icon: '➡', title: '右边缘动作', desc: '将鼠标移到屏幕最右侧时滚轮触发的动作' },
])

// 各边缘当前选中的动作（key 为 edge: 'left'/'right'）
const edgeSelection = ref<Record<string, string>>({ left: 'volume', right: 'brightness' })
const edgeWidth = ref(5)
const edgeLoading = ref(true)
const edgeSaving = ref(false)

function edgeActionLabel(v: string) {
  return EDGE_ACTION_OPTIONS.find(o => o.value === v)?.label ?? v
}
function edgeActionMeta(v: string) {
  return EDGE_ACTION_OPTIONS.find(o => o.value === v) ?? EDGE_ACTION_OPTIONS[0]
}

async function loadEdgeConfig() {
  edgeLoading.value = true
  try {
    const d = await apiGet('/api/edge')
    if (d.left)  edgeSelection.value.left  = d.left
    if (d.right) edgeSelection.value.right = d.right
    if (d.width) {
      // M3: 用 Number.isFinite 判断，避免合法值 "0" 被强制改为默认值
      const n = parseInt(d.width, 10)
      edgeWidth.value = Number.isFinite(n) ? n : 5
    }
  } catch (e) { console.error('[api]', e) }
  edgeLoading.value = false
}

async function saveEdgeSide(side: string, value: string) {
  edgeSaving.value = true
  try {
    await apiPost('/api/edge', { [side]: value })
  } catch (e) { console.error('[api]', e) }
  edgeSaving.value = false
}

async function saveEdgeWidth() {
  edgeSaving.value = true
  try {
    await apiPost('/api/edge', { width: String(edgeWidth.value) })
  } catch (e) { console.error('[api]', e) }
  edgeSaving.value = false
}

function onEdgeSelect(side: string, value: string) {
  edgeSelection.value[side] = value
  saveEdgeSide(side, value)
  showMsg(`已设置${side === 'left' ? '左' : '右'}边缘：${edgeActionLabel(value)}`)
}

// 手势视觉配置：从后端加载（settings.json 持久化，主程序文件监听自动重载）
const gestureVisualLoading = ref(true)
async function loadGestureConfig() {
  gestureVisualLoading.value = true
  try {
    const d = await apiGet('/api/gesture')
    if (d.trailColor)   trailColor.value = d.trailColor
    if (d.successColor) successColor.value = d.successColor
    if (d.lineWidth) {
      // M3: 用 Number.isFinite 判断，避免合法值 "0" 被强制改为默认值
      const n = parseInt(d.lineWidth, 10)
      lineWidth.value = Number.isFinite(n) ? n : 4
    }
  } catch (e) { console.error('[api]', e) }
  gestureVisualLoading.value = false
}

async function saveGestureVisual(key: 'trailColor' | 'successColor' | 'lineWidth') {
  const value = key === 'lineWidth' ? String(lineWidth.value) : (key === 'trailColor' ? trailColor.value : successColor.value)
  try {
    await apiPost('/api/gesture', { [key]: value })
    showMsg(`已保存手势${key === 'trailColor' ? '轨迹颜色' : key === 'successColor' ? '成功颜色' : '线条粗细'}`)
  } catch (e) { console.error('[api]', e) }
}

// 全局屏蔽进程列表：从后端加载，增删后整体 POST 保存
const blocklistLoading = ref(true)
const blocklistSaving = ref(false)
let blocklistSaveTimer: ReturnType<typeof setTimeout> | null = null
async function loadBlocklist() {
  blocklistLoading.value = true
  try {
    const arr = await apiGet('/api/blocklist')
    if (Array.isArray(arr)) blockList.value = arr
  } catch (e) { console.error('[api]', e) }
  blocklistLoading.value = false
}

// G7: 防抖 400ms，避免连续增删触发并发 POST 竞态
function saveBlocklist() {
  if (blocklistSaveTimer) clearTimeout(blocklistSaveTimer)
  blocklistSaveTimer = setTimeout(async () => {
    blocklistSaving.value = true
    try { await apiPost('/api/blocklist', blockList.value) } catch (e) { console.error('[api]', e) }
    blocklistSaving.value = false
  }, 400)
}

// 应用规则：针对特定进程覆盖某方向的手势动作
interface AppRule {
  id: number
  process: string
  gesture: string
  action: string
  enabled: boolean
}

const appRules = ref<AppRule[]>([])
let appRuleNextId = 1
const appRulesLoading = ref(true)
const appRulesSaving = ref(false)
let appRulesSaveTimer: ReturnType<typeof setTimeout> | null = null

async function loadAppRules() {
  appRulesLoading.value = true
  try {
    const arr = await apiGet('/api/appRules')
    if (Array.isArray(arr)) {
      // 字段规范化：防止后端返回异常 id（字符串/缺失）导致 appRuleNextId = NaN
      appRules.value = arr.map((r: any) => ({
        id: Number(r.id) || 0,
        process: String(r.process || ''),
        gesture: String(r.gesture || '上'),
        action: String(r.action || 'copy'),
        enabled: r.enabled !== false,
      }))
      appRuleNextId = appRules.value.reduce((m: number, r: AppRule) => Math.max(m, r.id), 0) + 1
    }
  } catch (e) { console.error('[api]', e) }
  appRulesLoading.value = false
}

// G7: 防抖 400ms，避免连续增删/切换触发并发 POST 竞态
function saveAppRules() {
  if (appRulesSaveTimer) clearTimeout(appRulesSaveTimer)
  appRulesSaveTimer = setTimeout(async () => {
    appRulesSaving.value = true
    try { await apiPost('/api/appRules', appRules.value) } catch (e) { console.error('[api]', e) }
    appRulesSaving.value = false
  }, 400)
}

function addAppRule() {
  appRules.value.push({ id: appRuleNextId++, process: '', gesture: '上', action: 'copy', enabled: true })
  saveAppRules()
}

function deleteAppRule(id: number) {
  const idx = appRules.value.findIndex(r => r.id === id)
  if (idx > -1) {
    appRules.value.splice(idx, 1)
    saveAppRules()
  }
}

function toggleAppRule(rule: AppRule) {
  rule.enabled = !rule.enabled
  saveAppRules()
}

function onAppRuleProcessChange(rule: AppRule) {
  rule.process = rule.process.trim().toLowerCase()
  saveAppRules()
}

function onAppRuleGestureChange(rule: AppRule, value: string) {
  rule.gesture = value
  saveAppRules()
}

function onAppRuleActionChange(rule: AppRule, value: string) {
  rule.action = value
  saveAppRules()
}

const KEY_LABELS: Record<string, string> = {
  'E': 'E', 'D': 'D', 'S': 'S', 'F': 'F', 'A': 'A', 'G': 'G',
  'P': 'P', 'OEM_1': ';', 'W': 'W', 'R': 'R', 'BACK': 'Backspace',
  'Y': 'Y', 'B': 'B', 'N': 'N', 'M': 'M',
  'I': 'I', 'K': 'K', 'J': 'J', 'L': 'L', 'U': 'U', 'O': 'O', 'H': 'H',
  'OEM_PERIOD': '.', 'OEM_COMMA': ',',
  'OEM_4': '[', 'OEM_6': ']', 'OEM_7': "'", 'OEM_2': '/',
  'OEM_MINUS': '-', 'OEM_PLUS': '=',
  '9': '9',
  'Q': 'Q', 'Z': 'Z', 'T': 'T', 'C': 'C', 'X': 'X', 'V': 'V',
  'F1': 'F1', 'F2': 'F2', 'F3': 'F3', 'F4': 'F4', 'F5': 'F5',
  'F6': 'F6', 'F7': 'F7', 'F8': 'F8', 'F12': 'F12',
  'TAB': 'Tab', 'SPACE': 'Space', 'ENTER': 'Enter',
  'OEM_3': '`', 'OEM_5': '\\',
}

const allActions = ref<ActionDef[]>([
  { id: 'move_up_1', name: '↑ 上移 1', group: 'basic' },
  { id: 'move_down_1', name: '↓ 下移 1', group: 'basic' },
  { id: 'move_left_1', name: '← 左移 1', group: 'basic' },
  { id: 'move_right_1', name: '→ 右移 1', group: 'basic' },
  { id: 'move_word_left_1', name: '← 左移单词', group: 'basic' },
  { id: 'move_word_right_1', name: '→ 右移单词', group: 'basic' },
  { id: 'home', name: '跳至行首', group: 'basic' },
  { id: 'end', name: '跳至行尾', group: 'basic' },
  { id: 'backspace', name: '← 退格删除', group: 'basic' },
  { id: 'delete', name: '→ Delete', group: 'basic' },
  { id: 'delete_line', name: '删除整行', group: 'basic' },
  { id: 'move_up_5', name: '↑ 上移 5', group: 'basic' },
  { id: 'move_down_5', name: '↓ 下移 5', group: 'basic' },
  { id: 'select_word_right', name: '→ 选单词', group: 'basic' },
  { id: 'select_down_5', name: '↓ 选 5 行', group: 'basic' },
  { id: 'select_up', name: '↑ 向上选', group: 'basic' },
  { id: 'select_down', name: '↓ 向下选', group: 'basic' },
  { id: 'select_left', name: '← 向左选', group: 'basic' },
  { id: 'select_right', name: '→ 向右选', group: 'basic' },
  { id: 'select_home', name: '选至行首', group: 'basic' },
  { id: 'select_end', name: '选至行尾', group: 'basic' },
  { id: 'select_word_left', name: '← 选单词', group: 'basic' },
  { id: 'delete_to_line_start', name: '删至行首', group: 'basic' },
  { id: 'delete_to_line_end', name: '删至行尾', group: 'basic' },
  { id: 'wrap_angle', name: '包裹 <>', group: 'basic' },
  { id: 'wrap_braces', name: '包裹 {} (未选中删至行首)', group: 'basic' },
  { id: 'wrap_brackets', name: '包裹 []', group: 'basic' },
  { id: 'wrap_quotes', name: '包裹 ""', group: 'basic' },
  { id: 'wrap_parens', name: '包裹 ()', group: 'basic' },
  { id: 'toggle_transparency', name: '透明度切换', group: 'basic' },
  { id: 'toggle_always_on_top', name: '置顶切换', group: 'basic' },
  { id: 'do_nothing', name: '无操作', group: 'basic' },
  { id: 'move_up_3', name: '↑ 上移 3', group: 'lalt' },
  { id: 'move_down_3', name: '↓ 下移 3', group: 'lalt' },
  { id: 'move_left_5', name: '← 左移 5', group: 'lalt' },
  { id: 'move_right_5', name: '→ 右移 5', group: 'lalt' },
  { id: 'move_word_left_3', name: '← 左移 3 单词', group: 'lalt' },
  { id: 'move_word_right_3', name: '→ 右移 3 单词', group: 'lalt' },
  { id: 'page_begin', name: '跳至页首', group: 'lalt' },
  { id: 'page_end', name: '跳至页尾', group: 'lalt' },
  { id: 'select_up_3', name: '↑ 向上选 3', group: 'lalt' },
  { id: 'select_down_3', name: '↓ 向下选 3', group: 'lalt' },
  { id: 'select_left_5', name: '← 向左选 5', group: 'lalt' },
  { id: 'select_right_5', name: '← 右移 5', group: 'lalt' },
  { id: 'select_up_30', name: '↑ 向上选 30', group: 'lalt' },
  { id: 'select_down_30', name: '↓ 向下选 30', group: 'lalt' },
  { id: 'select_word_left_3', name: '← 选 3 单词', group: 'lalt' },
  { id: 'select_word_right_3', name: '→ 选 3 单词', group: 'lalt' },
  { id: 'select_current_line', name: '选中当前行', group: 'lalt' },
  { id: 'select_to_page_top', name: '选至页首', group: 'lalt' },
  { id: 'select_to_page_bottom', name: '选至页尾', group: 'lalt' },
  { id: 'delete_word_back', name: '← 删单词', group: 'lalt' },
  { id: 'delete_word_forward', name: '→ 删单词', group: 'lalt' },
  { id: 'delete_to_page_start', name: '删至页首', group: 'lalt' },
  { id: 'delete_to_page_end', name: '删至页尾', group: 'lalt' },
  { id: 'delete_all', name: '全选删除', group: 'lalt' },
  { id: 'activate_center_window', name: '激活中央窗口', group: 'lalt' },
  { id: 'send_to_bottom', name: '窗口置底', group: 'lalt' },
  { id: 'scroll_down_line', name: '下滚一行', group: 'lalt' },
  { id: 'jump_page_top', name: '跳至页顶', group: 'lalt' },
  { id: 'jump_page_bottom', name: '跳至页底', group: 'lalt' },
])

const settings = ref<Settings>({ basic: {}, lalt: {} })
const activeKeyTab = ref<'basic' | 'lalt'>('basic')
const listeningAction = ref<string | null>(null)
const message = ref('')
const messageError = ref(false)

interface ConflictInfo {
  primaryId: string
  primaryName: string
  overridden: { id: string; name: string }[]
}
const conflictActions = ref<Record<string, ConflictInfo>>({})

const filteredActions = computed(() => allActions.value.filter(a => a.group === activeKeyTab.value))
const modifierPrefix = computed(() => activeKeyTab.value === 'basic' ? 'Caps+' : 'Caps+LAlt+')

function toggleSection(id: string) {
  if (expandedSections.value.has(id)) expandedSections.value.delete(id)
  else expandedSections.value.add(id)
}
function selectNav(id: string) { activeNavId.value = id }
function isNavActive(id: string): boolean { return activeNavId.value === id }
function addBlockItem() {
  const val = blockInput.value.trim().toLowerCase()
  if (val && !blockList.value.includes(val)) {
    blockList.value.push(val)
    saveBlocklist()
  }
  blockInput.value = ''
}
function removeBlockItem(item: string) {
  const idx = blockList.value.indexOf(item)
  if (idx > -1) {
    blockList.value.splice(idx, 1)
    saveBlocklist()
  }
}
function toggleRule(rule: GestureRule) { rule.enabled = !rule.enabled; saveGestures() }
function deleteRule(id: number) {
  const idx = gestureRules.value.findIndex(r => r.id === id)
  if (idx > -1) gestureRules.value.splice(idx, 1)
  saveGestures()
}
function addRule() {
  gestureRules.value.push({ id: gestureNextId++, gesture: '上', action: 'copy', enabled: true })
  saveGestures()
}
function onRuleGestureChange(rule: GestureRule, value: string) { rule.gesture = value; saveGestures() }
function onRuleActionChange(rule: GestureRule, value: string) { rule.action = value; saveGestures() }

async function loadGestures() {
  gesturesLoading.value = true
  try {
    const arr = await apiGet('/api/gestures')
    if (Array.isArray(arr) && arr.length > 0) {
      gestureRules.value = arr.map((r: any) => ({
        id: Number(r.id) || 0, gesture: String(r.gesture || ''),
        action: String(r.action || ''), enabled: r.enabled !== false,
      }))
    } else {
      gestureRules.value = []
    }
    gestureNextId = gestureRules.value.reduce((m, r) => Math.max(m, r.id), 0) + 1
  } catch (e) { console.error('[api]', e) }
  gesturesLoading.value = false
}
// P4: 防抖 400ms，避免连续 toggle/拖拽触发并发 POST 整体替换竞态
function saveGestures() {
  if (gesturesSaveTimer) clearTimeout(gesturesSaveTimer)
  gesturesSaveTimer = setTimeout(async () => {
    gesturesSaving.value = true
    try {
      await apiPost('/api/gestures', gestureRules.value.map(r => ({
        id: r.id, gesture: r.gesture, action: r.action, enabled: r.enabled,
      })))
    } catch (e) { console.error('[api]', e) }
    gesturesSaving.value = false
  }, 400)
}

function getBoundKey(actionId: string): string {
  const map = activeKeyTab.value === 'basic' ? settings.value.basic : settings.value.lalt
  for (const [key, action] of Object.entries(map)) if (action === actionId) return key
  for (const [key, info] of Object.entries(conflictActions.value))
    if (info.overridden.some(o => o.id === actionId)) return key
  return ''
}
function getKeyLabel(code: string): string { return KEY_LABELS[code] || code }
function isConflict(actionId: string): boolean {
  for (const info of Object.values(conflictActions.value)) {
    if (info.primaryId === actionId) return true
    if (info.overridden.some(o => o.id === actionId)) return true
  }
  return false
}
function getConflictTooltip(actionId: string): string {
  for (const info of Object.values(conflictActions.value)) {
    if (info.primaryId === actionId) return '覆盖了「' + info.overridden.map(o => o.name).join('、') + '」的按键，当前设置优先'
    const ov = info.overridden.find(o => o.id === actionId)
    if (ov) return '被「' + info.primaryName + '」覆盖，按键无效'
  }
  return ''
}

// M5: 所有请求 5 秒超时，避免后端卡死时 fetch 永久挂起
async function apiGet(path: string) {
  const ctrl = new AbortController()
  const timer = setTimeout(() => ctrl.abort(), 5000)
  try {
    const res = await fetch(path, { signal: ctrl.signal })
    if (!res.ok) throw new Error(`${res.status}`)
    return res.json()
  } finally { clearTimeout(timer) }
}
async function apiPost(path: string, body: unknown) {
  const ctrl = new AbortController()
  const timer = setTimeout(() => ctrl.abort(), 5000)
  try {
    const res = await fetch(path, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body), signal: ctrl.signal })
    if (!res.ok) throw new Error(`${res.status}`)
    return res.json()
  } finally { clearTimeout(timer) }
}

async function loadSettings() { try { settings.value = await apiGet('/api/settings') } catch (e) { showMsg('加载设置失败: ' + e, true) } }

async function updateBinding(actionId: string, newKey: string) {
  try {
    const oldKey = getBoundKey(actionId)
    const map = activeKeyTab.value === 'basic' ? settings.value.basic : settings.value.lalt
    const actionName = allActions.value.find(a => a.id === actionId)?.name || actionId
    const overriddenActionId = (map[newKey] && map[newKey] !== actionId) ? map[newKey] : null
    const existingConflict = conflictActions.value[newKey]
    const chainOverridden: { id: string; name: string }[] = []
    if (existingConflict) { chainOverridden.push({ id: existingConflict.primaryId, name: existingConflict.primaryName }); for (const o of existingConflict.overridden) chainOverridden.push(o) }
    await apiPost('/api/settings', { group: activeKeyTab.value, key: newKey, action: actionId })
    if (oldKey && oldKey !== newKey) await apiPost('/api/settings', { group: activeKeyTab.value, key: oldKey, action: '' })
    settings.value = await apiGet('/api/settings')
    const newConflicts: Record<string, ConflictInfo> = {}
    for (const [key, info] of Object.entries(conflictActions.value)) {
      if (key === newKey || info.primaryId === actionId) continue
      const filtered = info.overridden.filter(o => o.id !== actionId)
      if (filtered.length > 0) newConflicts[key] = { primaryId: info.primaryId, primaryName: info.primaryName, overridden: filtered }
    }
    const overriddenList = [...chainOverridden]
    if (overriddenActionId && !overriddenList.some(o => o.id === overriddenActionId)) {
      const act = allActions.value.find(a => a.id === overriddenActionId)
      if (act) overriddenList.push({ id: act.id, name: act.name })
    }
    if (overriddenList.length > 0) {
      newConflicts[newKey] = { primaryId: actionId, primaryName: actionName, overridden: overriddenList }
      showMsg('⚠ 按键冲突：已覆盖「' + overriddenList.map(o => o.name).join('、') + '」，当前设置优先', true)
    } else showMsg('已保存')
    conflictActions.value = newConflicts
  } catch (e) { showMsg('保存失败: ' + e, true) }
}

async function unbindAction(actionId: string) {
  const key = getBoundKey(actionId); if (!key) return
  try {
    await apiPost('/api/settings', { group: activeKeyTab.value, key, action: '' })
    settings.value = await apiGet('/api/settings')
    const newConflicts = { ...conflictActions.value }
    for (const [ckey, info] of Object.entries(newConflicts)) {
      if (info.primaryId === actionId) delete newConflicts[ckey]
      else { info.overridden = info.overridden.filter(o => o.id !== actionId); if (info.overridden.length === 0) delete newConflicts[ckey] }
    }
    conflictActions.value = newConflicts; showMsg('已取消绑定')
  } catch (e) { showMsg('操作失败: ' + e, true) }
}

async function resetAll() {
  if (!confirm('确定要恢复所有默认设置吗？')) return
  try {
    settings.value = await apiPost('/api/reset', {})
    conflictActions.value = {}
    // 重新加载各配置段，让 UI 显示与后端同步
    await Promise.all([loadEdgeConfig(), loadGestures(), loadGestureConfig(), loadBlocklist(), loadAppRules()])
    showMsg('已恢复默认设置')
  } catch (e) { showMsg('重置失败: ' + e, true) }
}

function startListening(actionId: string) { listeningAction.value = actionId }
let showMsgTimer: ReturnType<typeof setTimeout> | null = null
function showMsg(text: string, isError = false) {
  // L7: 保存 timer ID，新调用时 clearTimeout 旧的，避免旧定时器清空新消息
  if (showMsgTimer) clearTimeout(showMsgTimer)
  message.value = text
  messageError.value = isError
  showMsgTimer = setTimeout(() => { message.value = ''; showMsgTimer = null }, 4000)
}

function keyEventToName(e: KeyboardEvent): string | null {
  if (['CapsLock','AltLeft','AltRight','ControlLeft','ControlRight','ShiftLeft','ShiftRight','MetaLeft','MetaRight'].includes(e.code)) return null
  if (e.code === 'Backspace') return 'BACK'; if (e.code === 'Tab') return 'TAB'
  if (e.code === 'Space') return 'SPACE'; if (e.code === 'Enter') return 'ENTER'
  if (e.code === 'F1') return 'F1'; if (e.code === 'F2') return 'F2'; if (e.code === 'F3') return 'F3'
  if (e.code === 'F4') return 'F4'; if (e.code === 'F5') return 'F5'; if (e.code === 'F6') return 'F6'
  if (e.code === 'F7') return 'F7'; if (e.code === 'F8') return 'F8'; if (e.code === 'F12') return 'F12'
  if (e.code === 'Semicolon') return 'OEM_1'; if (e.code === 'Slash') return 'OEM_2'
  if (e.code === 'BracketLeft') return 'OEM_4'; if (e.code === 'BracketRight') return 'OEM_6'
  if (e.code === 'Quote') return 'OEM_7'
  if (e.code === 'Period') return 'OEM_PERIOD'; if (e.code === 'Comma') return 'OEM_COMMA'
  if (e.code === 'Minus') return 'OEM_MINUS'; if (e.code === 'Equal') return 'OEM_PLUS'
  if (e.code === 'Backquote') return 'OEM_3'; if (e.code === 'Backslash') return 'OEM_5'
  if (e.code.startsWith('Key')) return e.code.slice(3).toUpperCase()
  if (e.code.startsWith('Digit')) return e.code.slice(5)
  return null
}

function onKeyDown(e: KeyboardEvent) {
  if (!listeningAction.value) return; e.preventDefault(); e.stopPropagation()
  const keyName = keyEventToName(e); if (!keyName) return
  const actionId = listeningAction.value; listeningAction.value = null; updateBinding(actionId, keyName)
}
function onMouseDown(e: MouseEvent) { if (listeningAction.value && !(e.target as HTMLElement).closest('.key-badge')) listeningAction.value = null }

function sendNativeMsg(msg: string) { try { if ((window as any).chrome?.webview) (window as any).chrome.webview.postMessage(msg) } catch (_) {} }
function onTitleBarMouseDown(e: MouseEvent) { if ((e.target as HTMLElement).closest('.win-btn')) return; sendNativeMsg('startDrag') }
function onClose() { sendNativeMsg('close') }
function onMinimize() { sendNativeMsg('minimize') }
function onToggleMaximize() { sendNativeMsg('toggleMaximize') }

const pageTitles: Record<string, string> = {
  'general-settings': '常规设置', 'global-block': '全局屏蔽', 'action-library': '动作库',
  'basic-settings': '基础设置', 'gesture-manager': '轨迹管理', 'global-rules': '全局规则', 'app-rules': '应用规则',
  'screen-edge': '屏幕边缘',
}
const currentTitle = computed(() => pageTitles[activeNavId.value] || '设置')

const draggingRule = ref<GestureRule | null>(null)
function onDragStart(rule: GestureRule) { draggingRule.value = rule }
function onDrop(target: GestureRule) {
  if (!draggingRule.value || draggingRule.value.id === target.id) return
  const fromIdx = gestureRules.value.findIndex(r => r.id === draggingRule.value!.id)
  const toIdx = gestureRules.value.findIndex(r => r.id === target.id)
  if (fromIdx < 0 || toIdx < 0) return
  // M2: fromIdx < toIdx 时，splice 移除后 toIdx 仍指向原 target 的下一个元素，
  // 需要先 -1 才能让 moved 落在 target 的位置
  const [moved] = gestureRules.value.splice(fromIdx, 1)
  gestureRules.value.splice(fromIdx < toIdx ? toIdx - 1 : toIdx, 0, moved)
  draggingRule.value = null
  saveGestures()
}

onMounted(() => {
  loadSettings()
  loadEdgeConfig()
  loadGestures()
  loadGestureConfig()
  loadBlocklist()
  loadAppRules()
  applyTheme(selectedTheme.value)
  document.addEventListener('keydown', onKeyDown, true)
  document.addEventListener('mousedown', onMouseDown)
})
onUnmounted(() => {
  document.removeEventListener('keydown', onKeyDown, true)
  document.removeEventListener('mousedown', onMouseDown)
  if (systemThemeListener) {
    systemThemeMedia.removeEventListener('change', systemThemeListener)
    systemThemeListener = null
  }
  // M1: 清理防抖定时器，避免组件卸载后仍触发 fetch
  if (blocklistSaveTimer) { clearTimeout(blocklistSaveTimer); blocklistSaveTimer = null }
  if (appRulesSaveTimer) { clearTimeout(appRulesSaveTimer); appRulesSaveTimer = null }
  if (gesturesSaveTimer) { clearTimeout(gesturesSaveTimer); gesturesSaveTimer = null }
})
</script>

<template>
  <div class="app">
    <header class="title-bar" @mousedown="onTitleBarMouseDown">
      <div class="title-brand">
        <svg width="16" height="16" viewBox="0 0 24 24" fill="none" class="logo-svg">
          <rect x="2" y="6" width="20" height="12" rx="3" stroke="currentColor" stroke-width="1.8"/>
          <rect x="5" y="9" width="2.8" height="2.8" rx="0.7" fill="currentColor"/>
          <rect x="9.2" y="9" width="2.8" height="2.8" rx="0.7" fill="currentColor"/>
          <rect x="13.4" y="9" width="2.8" height="2.8" rx="0.7" fill="currentColor"/>
          <rect x="17.6" y="9" width="1.5" height="5.5" rx="0.8" fill="currentColor"/>
        </svg>
        <span class="title-text">CapsCursor</span>
      </div>
      <div class="title-ctrl">
        <button class="win-btn" @click="onMinimize"><svg width="10" height="10" viewBox="0 0 10 2"><rect width="10" height="2" rx="1" fill="currentColor"/></svg></button>
        <button class="win-btn" @click="onToggleMaximize"><svg width="10" height="10" viewBox="0 0 10 10"><rect x="0.5" y="0.5" width="9" height="9" rx="1.5" fill="none" stroke="currentColor" stroke-width="1.2"/></svg></button>
        <button class="win-btn win-btn-close" @click="onClose"><svg width="10" height="10" viewBox="0 0 10 10"><path d="M1,1 L9,9 M9,1 L1,9" stroke="currentColor" stroke-width="1.4" stroke-linecap="round"/></svg></button>
      </div>
    </header>

    <div class="layout">
      <nav class="sidebar">
        <template v-for="sec in navItems" :key="sec.id">
          <div class="nav-sec" :class="{ open: expandedSections.has(sec.id) }" @click="toggleSection(sec.id)">
            <span class="nav-sec-icon">
              <svg v-if="sec.id === 'global'" width="16" height="16" viewBox="0 0 20 20" fill="none"><circle cx="10" cy="10" r="8" stroke="currentColor" stroke-width="1.4"/><path d="M10 2v16M2 10h16" stroke="currentColor" stroke-width="1.4" stroke-linecap="round"/></svg>
              <svg v-else-if="sec.id === 'mouse-gesture'" width="16" height="16" viewBox="0 0 20 20" fill="none"><path d="M14 8.5l-4 4-4-4" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/><path d="M6 14h8" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"/></svg>
              <svg v-else-if="sec.id === 'capslock'" width="16" height="16" viewBox="0 0 20 20" fill="none"><rect x="3" y="2" width="14" height="16" rx="3" stroke="currentColor" stroke-width="1.4"/><rect x="6" y="12" width="8" height="3" rx="1" fill="currentColor"/></svg>
              <svg v-else-if="sec.id === 'tools'" width="16" height="16" viewBox="0 0 20 20" fill="none"><circle cx="10" cy="7" r="2.5" stroke="currentColor" stroke-width="1.4"/><path d="M10 2v2.5M10 9.5v8M6.5 7.5H4M16 7.5h-2.5" stroke="currentColor" stroke-width="1.4" stroke-linecap="round"/></svg>
            </span>
            <span class="nav-sec-label">{{ sec.label }}</span>
            <svg width="10" height="10" viewBox="0 0 10 10" class="nav-sec-arrow"><path d="M2.5 3.75L5 6.25L7.5 3.75" stroke="currentColor" stroke-width="1.3" fill="none" stroke-linecap="round" stroke-linejoin="round"/></svg>
          </div>
          <div v-if="expandedSections.has(sec.id)" class="nav-sub">
            <div v-for="ch in sec.children" :key="ch.id" :class="['nav-item', { active: isNavActive(ch.id) }]" @click="selectNav(ch.id)">
              <span>{{ ch.label }}</span>
            </div>
          </div>
        </template>
      </nav>

      <main class="content">
        <div class="content-top">
          <h2>{{ currentTitle }}</h2>
          <button class="btn-reset" @click="resetAll">恢复默认</button>
        </div>

        <!-- 常规设置 -->
        <template v-if="activeNavId === 'general-settings'">
          <div class="card"><div class="card-title">界面个性化</div>
            <div class="form-row"><div class="form-group"><label>界面语言</label><select v-model="selectedLanguage"><option v-for="(o,i) in languageOptions" :key="i" :value="i">{{ o }}</option></select></div><div class="form-group"><label>外观主题</label><select v-model="selectedTheme"><option v-for="(o,i) in themeOptions" :key="i" :value="i">{{ o }}</option></select></div></div>
          </div>
        </template>

        <!-- 全局屏蔽 -->
        <template v-if="activeNavId === 'global-block'">
          <div class="card"><div class="card-title">屏蔽行为</div>
            <div class="tog-row"><div class="tog-info"><div class="tog-label">全屏时停用全局功能</div><div class="tog-desc">当前前台窗口全屏时，不启动手势、寻找鼠标、Alt操作、屏幕边缘和快捷键动作。</div></div><label class="switch on"><span class="switch-knob"></span></label></div>
          </div>
          <div class="card"><div class="card-title">排除程序</div>
            <div class="block-desc">列表中的程序不会触发手势、寻找鼠标、Alt操作、屏幕边缘和快捷键动作。</div>
            <div class="block-list"><div v-for="item in blockList" :key="item" class="block-item"><span>{{ item }}</span><button class="block-del" @click="removeBlockItem(item)">
              <svg width="12" height="12" viewBox="0 0 12 12"><path d="M3 3l6 6M9 3l-6 6" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"/></svg>
            </button></div></div>
            <div class="block-add"><input v-model="blockInput" class="input" placeholder="输入程序名称，如 cs2.exe" @keydown.enter="addBlockItem"/><button class="btn-icon" @click="addBlockItem">
              <svg width="14" height="14" viewBox="0 0 14 14"><path d="M7 2v10M2 7h10" stroke="currentColor" stroke-width="1.8" stroke-linecap="round"/></svg>
            </button></div>
          </div>
        </template>

        <!-- 基础设置 -->
        <template v-if="activeNavId === 'basic-settings'">
          <div class="card"><div class="card-title">视觉效果</div>
            <div class="color-row"><div class="form-group"><label>手势轨迹颜色</label><div class="hint">手势绘制时的线条颜色，修改后立即生效。</div><div class="color-wrap"><input type="color" v-model="trailColor" @change="saveGestureVisual('trailColor')"/><code>{{ trailColor }}</code></div></div><div class="form-group"><label>识别成功颜色</label><div class="hint">手势匹配成功时的线条颜色，修改后立即生效。</div><div class="color-wrap"><input type="color" v-model="successColor" @change="saveGestureVisual('successColor')"/><code>{{ successColor }}</code></div></div></div>
            <div class="form-group"><div class="slider-head"><label>轨迹线条粗细</label><span class="val">{{ lineWidth }} px</span></div><div class="hint">设置手势轨迹线条的宽度（像素），修改后立即生效。</div><input type="range" min="1" max="10" v-model.number="lineWidth" @change="saveGestureVisual('lineWidth')"/></div>
          </div>
        </template>

        <!-- 轨迹管理 -->
        <template v-if="activeNavId === 'gesture-manager'">
          <div class="gesture-grid"><div v-for="g in presetGestures" :key="g.label" class="g-card"><div class="g-icon">{{ g.icon }}</div><div class="g-label">{{ g.label }}</div></div></div>
        </template>

        <!-- 全局规则 -->
        <template v-if="activeNavId === 'global-rules'">
          <div class="card">
            <div class="card-title">手势规则</div>
            <div class="edge-intro" style="margin-bottom: 12px;">
              修改后会立即保存到 settings.json，CapsCursor.exe 会在约 300ms 内自动重载并应用新规则，无需重启。
            </div>
            <div class="rules-head"><span class="r-h"></span><span class="r-chk">状态</span><span class="r-ges">手势</span><span class="r-act">执行动作</span><span class="r-del"></span></div>
            <div class="rules-list">
              <div v-for="rule in gestureRules" :key="rule.id" class="rule-row" draggable="true" @dragstart="onDragStart(rule)" @dragover.prevent @drop="onDrop(rule)" :class="{ off: !rule.enabled }">
                <span class="r-h"><svg width="10" height="14" viewBox="0 0 10 14"><circle cx="2.5" cy="2.5" r="1.2"/><circle cx="7.5" cy="2.5" r="1.2"/><circle cx="2.5" cy="7" r="1.2"/><circle cx="7.5" cy="7" r="1.2"/><circle cx="2.5" cy="11.5" r="1.2"/><circle cx="7.5" cy="11.5" r="1.2"/></svg></span>
                <span class="r-chk"><label :class="['switch sm', { on: rule.enabled }]" @click="toggleRule(rule)"><span class="switch-knob"></span></label></span>
                <span class="r-ges">
                  <span class="r-badge">{{ gestureIcon(rule.gesture) }}</span>
                  <select class="rule-select" :value="rule.gesture" @change="onRuleGestureChange(rule, ($event.target as HTMLSelectElement).value)">
                    <option v-for="opt in GESTURE_OPTIONS" :key="opt.value" :value="opt.value">{{ opt.icon }} {{ opt.label }}</option>
                  </select>
                </span>
                <span class="r-act">
                  <select class="rule-select" :value="rule.action" @change="onRuleActionChange(rule, ($event.target as HTMLSelectElement).value)">
                    <option v-for="opt in GESTURE_ACTION_OPTIONS" :key="opt.value" :value="opt.value">{{ opt.label }}</option>
                  </select>
                </span>
                <span class="r-del"><button class="rule-del" @click="deleteRule(rule.id)">
                  <svg width="12" height="12" viewBox="0 0 12 12"><path d="M3 3l6 6M9 3l-6 6" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"/></svg>
                </button></span>
              </div>
              <div v-if="gestureRules.length === 0" class="empty-hint">暂无手势规则，点击下方按钮添加</div>
            </div>
            <button class="add-rule-btn" @click="addRule">+ 添加规则</button>
          </div>
        </template>

        <!-- 动作库 -->
        <template v-if="activeNavId === 'action-library'">
          <div class="tabs"><button :class="['tab', { active: activeKeyTab === 'basic' }]" @click="activeKeyTab = 'basic'"><kbd>Caps</kbd> 基础功能</button><button :class="['tab', { active: activeKeyTab === 'lalt' }]" @click="activeKeyTab = 'lalt'"><kbd>Caps+LAlt</kbd> 增强功能</button></div>
          <div class="bind-list"><div v-for="act in filteredActions" :key="act.id" :class="['bind-row', { highlight: listeningAction === act.id, conflict: isConflict(act.id) }]">
            <span class="bind-name">{{ act.name }}</span>
            <div class="bind-right">
              <span class="bind-mod">{{ modifierPrefix }}</span>
              <div v-if="getBoundKey(act.id)" :class="['key-badge', { listening: listeningAction === act.id, bound: listeningAction !== act.id, conflict: isConflict(act.id) }]" @click.stop="startListening(act.id)" :title="listeningAction === act.id ? '请按键...' : '点击修改'">
                <kbd>{{ listeningAction === act.id ? '...' : getKeyLabel(getBoundKey(act.id)) }}</kbd>
                <span v-if="listeningAction !== act.id" class="key-x" @click.stop="unbindAction(act.id)">
                  <svg width="8" height="8" viewBox="0 0 8 8"><path d="M2 2l4 4M6 2l-4 4" stroke="currentColor" stroke-width="1.3" stroke-linecap="round"/></svg>
                </span>
              </div>
              <div v-else :class="['key-badge', 'empty', { listening: listeningAction === act.id }]" @click.stop="startListening(act.id)"><kbd>{{ listeningAction === act.id ? '...' : '未绑定' }}</kbd></div>
              <span v-if="isConflict(act.id)" class="conflict-icon" :title="getConflictTooltip(act.id)">
                <svg width="14" height="14" viewBox="0 0 16 16"><path d="M8 1l2 5h5l-4 3 1.5 5L8 11l-4.5 3L5 9 1 6h5z" fill="currentColor"/></svg>
              </span>
            </div>
          </div></div>
        </template>

        <!-- 屏幕边缘 -->
        <template v-if="activeNavId === 'screen-edge'">
          <div class="card">
            <div class="card-title">功能说明</div>
            <div class="edge-intro">
              将鼠标指针移到屏幕左右两侧的最边缘，滚动滚轮即可触发指定动作。
              左/右边缘可独立配置，每个边缘可选：无操作、音量、亮度、上一曲/下一曲。
            </div>
          </div>

          <div class="card">
            <div class="card-title">边缘动作</div>
            <div class="edge-list">
              <div v-for="act in edgeActions" :key="act.id" class="edge-row">
                <div class="edge-icon" :class="'edge-' + act.edge">{{ act.icon }}</div>
                <div class="edge-info">
                  <div class="edge-title">{{ act.title }}</div>
                  <div class="edge-desc">{{ act.desc }}</div>
                  <div class="edge-action-tag">当前：{{ edgeActionMeta(edgeSelection[act.edge]).icon }} {{ edgeActionLabel(edgeSelection[act.edge]) }}</div>
                  <div class="edge-action-desc">{{ edgeActionMeta(edgeSelection[act.edge]).desc }}</div>
                </div>
                <div class="edge-control">
                  <select class="edge-select" :value="edgeSelection[act.edge]"
                          @change="onEdgeSelect(act.edge, ($event.target as HTMLSelectElement).value)">
                    <option v-for="opt in EDGE_ACTION_OPTIONS" :key="opt.value" :value="opt.value">
                      {{ opt.icon }} {{ opt.label }}
                    </option>
                  </select>
                </div>
              </div>
            </div>
          </div>

          <div class="card">
            <div class="card-title">参数设置</div>
            <div class="form-group">
              <div class="slider-head"><label>边缘触发宽度</label><span class="val">{{ edgeWidth }} px</span></div>
              <div class="hint">鼠标进入屏幕左/右边缘多少像素内时触发滚轮动作。值越小越不容易误触，但更难命中。</div>
              <input type="range" min="1" max="20" v-model.number="edgeWidth" @change="saveEdgeWidth"/>
            </div>
            <div class="edge-tips">
              <div class="edge-tip-item"><span class="edge-tip-dot vol"></span>音量调节：每次滚动一格，节流 50ms，使用系统媒体键。</div>
              <div class="edge-tip-item"><span class="edge-tip-dot bright"></span>亮度调节：累积滚动步数，节流 80ms，自动适配笔记本（ACPI）与外接显示器（DDC/CI）。</div>
              <div class="edge-tip-item"><span class="edge-tip-dot media"></span>上一曲/下一曲：节流 100ms，使用 VK_MEDIA_NEXT_TRACK / VK_MEDIA_PREV_TRACK。</div>
              <div class="edge-tip-item"><span class="edge-tip-dot warn"></span>"无操作"时滚轮会照常传递给底层窗口，不会拦截。</div>
              <div class="edge-tip-item"><span class="edge-tip-dot warn"></span>若亮度无法调节，通常是显示器不支持 DDC/CI 或显卡驱动未提供 WMI 接口，程序会在启动时自动检测并禁用。</div>
            </div>
          </div>
        </template>

        <!-- 应用规则 -->
        <template v-if="activeNavId === 'app-rules'">
          <div class="card">
            <div class="card-title">应用规则</div>
            <div class="edge-intro" style="margin-bottom: 12px;">
              为指定进程定义独立的手势动作，优先级高于全局规则。修改后立即保存到 settings.json，CapsCursor.exe 会在约 300ms 内自动重载。
            </div>
            <div class="rules-head"><span class="r-chk">状态</span><span class="r-proc">进程名</span><span class="r-ges">手势</span><span class="r-act">执行动作</span><span class="r-del"></span></div>
            <div class="rules-list">
              <div v-for="rule in appRules" :key="rule.id" class="rule-row" :class="{ off: !rule.enabled }">
                <span class="r-chk"><label :class="['switch sm', { on: rule.enabled }]" @click="toggleAppRule(rule)"><span class="switch-knob"></span></label></span>
                <span class="r-proc">
                  <input type="text" class="rule-input" v-model="rule.process" placeholder="如 chrome.exe" @change="onAppRuleProcessChange(rule)"/>
                </span>
                <span class="r-ges">
                  <span class="r-badge">{{ gestureIcon(rule.gesture) }}</span>
                  <select class="rule-select" :value="rule.gesture" @change="onAppRuleGestureChange(rule, ($event.target as HTMLSelectElement).value)">
                    <option v-for="opt in GESTURE_OPTIONS" :key="opt.value" :value="opt.value">{{ opt.icon }} {{ opt.label }}</option>
                  </select>
                </span>
                <span class="r-act">
                  <select class="rule-select" :value="rule.action" @change="onAppRuleActionChange(rule, ($event.target as HTMLSelectElement).value)">
                    <option v-for="opt in GESTURE_ACTION_OPTIONS" :key="opt.value" :value="opt.value">{{ opt.label }}</option>
                  </select>
                </span>
                <span class="r-del"><button class="rule-del" @click="deleteAppRule(rule.id)">
                  <svg width="12" height="12" viewBox="0 0 12 12"><path d="M3 3l6 6M9 3l-6 6" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"/></svg>
                </button></span>
              </div>
              <div v-if="appRules.length === 0" class="empty-hint">暂无应用规则，点击下方按钮添加</div>
            </div>
            <button class="add-rule-btn" @click="addAppRule">+ 添加规则</button>
          </div>
        </template>

        <transition name="toast"><div v-if="message" :class="['toast', { err: messageError }]">{{ message }}</div></transition>
      </main>
    </div>
  </div>
</template>

<style>
/* ================================================================
   CapsCursor Settings — Redesigned with Acrylic & Gradients
   ================================================================ */

/* ── 1. Reset & Root ── */
* {
  margin: 0;
  padding: 0;
  box-sizing: border-box;
}

html {
  scroll-behavior: smooth;
}

/* ── 2. Layout Variables (Default Theme "Crystal") ── */
:root {
  --font-sans: -apple-system, 'SF Pro Display', 'SF Pro Text', 'Helvetica Neue', 'PingFang SC', 'Microsoft YaHei', system-ui, sans-serif;
  --font-mono: 'SF Mono', Menlo, Consolas, monospace;
  --radius: 14px;
  --radius-sm: 10px;
  --radius-xs: 7px;
  --transition: 0.25s cubic-bezier(0.4, 0, 0.2, 1);

  /* Crystal theme variables — clean white */
  --bg: #f5f5f7;
  --sidebar-bg: #ffffff;
  --sidebar-bg-gradient: none;
  --card-bg: rgba(255, 255, 255, 0.82);
  --card-bg-solid: #ffffff;
  --text-primary: #1d1d1f;
  --text-secondary: #424245;
  --text-tertiary: #8e8e93;
  --accent: #007aff;
  --accent-hover: #0066d6;
  --accent-rgb: 0, 122, 255;
  --border: rgba(0, 0, 0, 0.06);
  --input-bg: rgba(255, 255, 255, 0.9);
  --input-border: #d1d1d6;
  --toggle-bg: #e5e5ea;
  --danger: #ff3b30;
  --success: #34c759;
  --warning: #ff9500;
  --scrollbar-thumb: rgba(0, 0, 0, 0.12);
  --scrollbar-thumb-hover: rgba(0, 0, 0, 0.22);
  --nav-active-bg: rgba(0, 122, 255, 0.08);
  --nav-active-indicator: #007aff;

  /* Layout */
  --tb-h: 44px;
  --side-w: 220px;
}

body {
  font-family: var(--font-sans);
  font-weight: 400;
  background: var(--bg);
  color: var(--text-primary);
  user-select: none;
  overflow: hidden;
  -webkit-font-smoothing: antialiased;
  font-smoothing: antialiased;
  -moz-osx-font-smoothing: grayscale;
  font-size: 14px;
  line-height: 1.6;
  letter-spacing: 0;
}

/* ── Scrollbar ── */
::-webkit-scrollbar {
  width: 8px;
}
::-webkit-scrollbar-track {
  background: transparent;
}
::-webkit-scrollbar-thumb {
  background: var(--scrollbar-thumb);
  border-radius: 4px;
}
::-webkit-scrollbar-thumb:hover {
  background: var(--scrollbar-thumb-hover);
}

/* ── 3. Title Bar ── */
.app {
  display: flex;
  flex-direction: column;
  height: 100vh;
  background: var(--bg);
}

.title-bar {
  display: flex;
  align-items: center;
  height: var(--tb-h);
  background: var(--card-bg-solid);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border-bottom: 1px solid var(--border);
  padding: 0 4px 0 16px;
  flex-shrink: 0;
  -webkit-app-region: drag;
  z-index: 10;
}

.title-brand {
  display: flex;
  align-items: center;
  gap: 10px;
  flex: 1;
  -webkit-app-region: no-drag;
}

.logo-svg {
  color: var(--accent);
  transition: color var(--transition);
}

.title-text {
  font-size: 14px;
  font-weight: 600;
  color: var(--text-primary);
  letter-spacing: -0.01em;
}

.title-ctrl {
  display: flex;
  -webkit-app-region: no-drag;
}

.win-btn {
  width: 46px;
  height: var(--tb-h);
  display: flex;
  align-items: center;
  justify-content: center;
  background: none;
  border: none;
  color: var(--text-tertiary);
  cursor: pointer;
  transition: background var(--transition), color var(--transition);
}

.win-btn:hover {
  background: var(--nav-active-bg);
  color: var(--text-primary);
}

.win-btn-close:hover {
  background: var(--danger);
  color: #ffffff;
}

/* ── 4. Layout ── */
.layout {
  display: flex;
  flex: 1;
  overflow: hidden;
}

/* ── 5. Sidebar ── */
.sidebar {
  width: var(--side-w);
  background: var(--sidebar-bg);
  background-image: var(--sidebar-bg-gradient);
  border-right: 1px solid var(--border);
  overflow-y: auto;
  flex-shrink: 0;
  padding: 10px 10px 20px;
  position: relative;
}

.sidebar::-webkit-scrollbar {
  width: 4px;
}
.sidebar::-webkit-scrollbar-thumb {
  background: var(--scrollbar-thumb);
  border-radius: 2px;
}

.nav-sec {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 14px;
  cursor: pointer;
  border-radius: var(--radius-sm);
  transition: background var(--transition);
  margin-bottom: 2px;
}

.nav-sec:hover {
  background: var(--nav-active-bg);
}

.nav-sec-icon {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 22px;
  height: 22px;
  flex-shrink: 0;
  color: var(--text-tertiary);
}

.nav-sec-label {
  font-size: 12px;
  font-weight: 600;
  color: var(--text-tertiary);
  letter-spacing: 0.08em;
  text-transform: uppercase;
  flex: 1;
}

.nav-sec-arrow {
  color: var(--text-tertiary);
  transition: transform var(--transition);
  flex-shrink: 0;
}

.nav-sec.open .nav-sec-arrow {
  transform: rotate(180deg);
}

.nav-sub {
  padding: 4px 0 10px 0;
  margin-left: 16px;
}

.nav-item {
  display: flex;
  align-items: center;
  padding: 10px 14px;
  border-radius: var(--radius-sm);
  cursor: pointer;
  font-size: 14px;
  font-weight: 500;
  color: var(--text-secondary);
  transition: background var(--transition), color var(--transition);
  margin-bottom: 2px;
  position: relative;
}

.nav-item:hover {
  background: var(--nav-active-bg);
  color: var(--text-primary);
}

.nav-item.active {
  background: var(--nav-active-bg);
  color: var(--accent);
  font-weight: 600;
}

/* Active indicator: accent-colored left bar */
.nav-item.active::before {
  content: '';
  position: absolute;
  left: 0;
  top: 50%;
  transform: translateY(-50%);
  width: 3px;
  height: 60%;
  border-radius: 0 3px 3px 0;
  background: var(--nav-active-indicator);
  animation: indicator-in 0.25s ease;
}

@keyframes indicator-in {
  from { height: 0%; opacity: 0; }
  to { height: 60%; opacity: 1; }
}

/* ── 6. Content Area ── */
.content {
  flex: 1;
  overflow-y: auto;
  padding: 32px 36px;
  background: var(--bg);
  position: relative;
}

.content::-webkit-scrollbar {
  width: 8px;
}

.content::-webkit-scrollbar-thumb {
  background: var(--scrollbar-thumb);
  border-radius: 4px;
}

.content-top {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 28px;
}

.content-top h2 {
  font-size: 24px;
  font-weight: 700;
  color: var(--text-primary);
  letter-spacing: -0.02em;
}

.btn-reset {
  padding: 8px 20px;
  font-size: 13px;
  font-weight: 500;
  font-family: var(--font-sans);
  color: var(--accent);
  background: rgba(var(--accent-rgb), 0.08);
  border: 1px solid rgba(var(--accent-rgb), 0.15);
  border-radius: var(--radius-sm);
  cursor: pointer;
  transition: background var(--transition), border-color var(--transition);
}

.btn-reset:hover {
  background: rgba(var(--accent-rgb), 0.14);
  border-color: rgba(var(--accent-rgb), 0.25);
}

/* ── 7. Card ── */
.card {
  background: var(--card-bg);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  padding: 22px 26px;
  margin-bottom: 18px;
  transition: border-color var(--transition), box-shadow var(--transition);
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.06);
}

.card-title {
  font-size: 15px;
  font-weight: 600;
  color: var(--text-primary);
  margin-bottom: 18px;
  letter-spacing: -0.01em;
}

/* ── 8. Toggle Switches ── */
.toggles {
  display: flex;
  flex-direction: column;
}

.tog-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 14px 0;
  border-bottom: 1px solid var(--border);
}

.tog-row:last-child {
  border-bottom: none;
}

.tog-info {
  display: flex;
  flex-direction: column;
  gap: 4px;
  flex: 1;
  padding-right: 18px;
}

.tog-label {
  font-size: 14px;
  font-weight: 500;
  color: var(--text-primary);
}

.tog-desc {
  font-size: 13px;
  color: var(--text-tertiary);
  line-height: 1.55;
}

/* Toggle switch */
.switch {
  width: 46px;
  height: 28px;
  border-radius: 14px;
  background: var(--toggle-bg);
  cursor: pointer;
  position: relative;
  transition: background var(--transition);
  flex-shrink: 0;
  display: block;
}

.switch.on {
  background: var(--accent);
}

.switch-knob {
  position: absolute;
  top: 2px;
  left: 2px;
  width: 24px;
  height: 24px;
  border-radius: 50%;
  background: #ffffff;
  transition: transform var(--transition);
  box-shadow: 0 1px 4px rgba(0, 0, 0, 0.18);
}

.switch.on .switch-knob {
  transform: translateX(18px);
}

.switch.sm {
  width: 40px;
  height: 24px;
  border-radius: 12px;
}

.switch.sm .switch-knob {
  width: 20px;
  height: 20px;
}

.switch.sm.on .switch-knob {
  transform: translateX(16px);
}

/* ── 9. Form Controls ── */
.form-row {
  display: flex;
  gap: 24px;
}

.form-group {
  flex: 1;
  display: flex;
  flex-direction: column;
  gap: 6px;
  margin-bottom: 20px;
}

.form-group:last-child {
  margin-bottom: 0;
}

.form-group label {
  font-size: 13px;
  font-weight: 500;
  color: var(--text-secondary);
  letter-spacing: 0.01em;
}

.form-group select {
  padding: 10px 36px 10px 14px;
  font-size: 14px;
  font-family: var(--font-sans);
  font-weight: 400;
  border: 1px solid var(--input-border);
  border-radius: var(--radius-sm);
  background: var(--input-bg);
  color: var(--text-primary);
  outline: none;
  cursor: pointer;
  appearance: none;
  background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='10' height='10' viewBox='0 0 10 10'%3E%3Cpath d='M2.5 3.75L5 6.25L7.5 3.75' stroke='%238e8e93' stroke-width='1.2' fill='none' stroke-linecap='round' stroke-linejoin='round'/%3E%3C/svg%3E");
  background-repeat: no-repeat;
  background-position: right 12px center;
  transition: border-color var(--transition), box-shadow var(--transition);
}

.form-group select:hover {
  border-color: var(--accent);
}

.form-group select:focus {
  border-color: var(--accent);
  box-shadow: 0 0 0 3px rgba(var(--accent-rgb), 0.12);
}

.hint {
  font-size: 13px;
  color: var(--text-tertiary);
  margin-bottom: 8px;
  line-height: 1.55;
}

.input {
  flex: 1;
  padding: 10px 14px;
  font-size: 14px;
  font-family: var(--font-sans);
  font-weight: 400;
  border: 1px solid var(--input-border);
  border-radius: var(--radius-sm);
  background: var(--input-bg);
  color: var(--text-primary);
  outline: none;
  transition: border-color var(--transition), box-shadow var(--transition);
}

.input:focus {
  border-color: var(--accent);
  box-shadow: 0 0 0 3px rgba(var(--accent-rgb), 0.12);
}

.input::placeholder {
  color: var(--text-tertiary);
}

.btn-icon {
  width: 38px;
  height: 38px;
  border-radius: var(--radius-sm);
  border: 1px solid var(--border);
  background: var(--card-bg);
  color: var(--text-secondary);
  cursor: pointer;
  transition: background var(--transition), border-color var(--transition), color var(--transition);
  display: flex;
  align-items: center;
  justify-content: center;
}

.btn-icon:hover {
  background: var(--accent);
  border-color: var(--accent);
  color: #ffffff;
}

/* ── 10. Block List ── */
.block-desc {
  font-size: 13px;
  color: var(--text-tertiary);
  margin-bottom: 14px;
  line-height: 1.6;
}

.block-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  margin-bottom: 14px;
}

.block-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 9px 14px;
  background: var(--card-bg);
  border: 1px solid var(--border);
  border-radius: var(--radius-sm);
  font-size: 13px;
  font-family: var(--font-mono);
  font-weight: 400;
  color: var(--text-primary);
  transition: border-color var(--transition);
}

.block-item:hover {
  border-color: rgba(var(--accent-rgb), 0.4);
}

.block-del {
  width: 24px;
  height: 24px;
  border-radius: var(--radius-xs);
  border: none;
  background: none;
  color: var(--text-tertiary);
  cursor: pointer;
  display: flex;
  align-items: center;
  justify-content: center;
  transition: background var(--transition), color var(--transition);
}

.block-del:hover {
  background: var(--danger);
  color: #ffffff;
}

.block-add {
  display: flex;
  gap: 8px;
}

/* ── 11. Slider ── */
.slider-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 2px;
}

.val {
  font-size: 12px;
  font-weight: 500;
  color: var(--accent);
  background: rgba(var(--accent-rgb), 0.08);
  padding: 3px 12px;
  border-radius: 12px;
  font-family: var(--font-mono);
}

input[type=range] {
  width: 100%;
  height: 5px;
  -webkit-appearance: none;
  appearance: none;
  background: var(--toggle-bg);
  border-radius: 3px;
  outline: none;
  transition: background var(--transition);
}

input[type=range]::-webkit-slider-thumb {
  -webkit-appearance: none;
  width: 22px;
  height: 22px;
  border-radius: 50%;
  background: #ffffff;
  cursor: pointer;
  box-shadow: 0 1px 6px rgba(0, 0, 0, 0.15), 0 0 0 0.5px rgba(0, 0, 0, 0.06);
  transition: box-shadow var(--transition);
  border: none;
}

input[type=range]::-webkit-slider-thumb:hover {
  box-shadow: 0 2px 10px rgba(0, 0, 0, 0.22), 0 0 0 0.5px rgba(0, 0, 0, 0.06);
}

/* ── 12. Color Picker ── */
.color-row {
  display: flex;
  gap: 28px;
}

.color-wrap {
  display: flex;
  align-items: center;
  gap: 12px;
  margin-top: 4px;
}

input[type=color] {
  width: 42px;
  height: 42px;
  border: 1px solid var(--border);
  border-radius: var(--radius-sm);
  cursor: pointer;
  padding: 3px;
  background: var(--input-bg);
  transition: border-color var(--transition);
}

input[type=color]:hover {
  border-color: var(--accent);
}

.color-wrap code {
  font-size: 13px;
  font-family: var(--font-mono);
  color: var(--text-tertiary);
  background: var(--card-bg);
  padding: 4px 10px;
  border-radius: var(--radius-xs);
  font-weight: 400;
}

/* ── 13. Gesture Grid ── */
.gesture-grid {
  display: grid;
  grid-template-columns: repeat(4, 1fr);
  gap: 14px;
}

.g-card {
  background: var(--card-bg);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  padding: 26px 16px;
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 10px;
  cursor: pointer;
  transition: border-color var(--transition), background var(--transition), transform var(--transition);
}

.g-card:hover {
  border-color: rgba(var(--accent-rgb), 0.3);
  background: rgba(var(--accent-rgb), 0.06);
  transform: translateY(-1px);
}

.g-icon {
  font-size: 24px;
  color: var(--accent);
  width: 48px;
  height: 48px;
  display: flex;
  align-items: center;
  justify-content: center;
  background: rgba(var(--accent-rgb), 0.08);
  border-radius: var(--radius-sm);
  transition: background var(--transition), color var(--transition);
}

.g-card:hover .g-icon {
  background: var(--accent);
  color: #ffffff;
}

.g-label {
  font-size: 13px;
  color: var(--text-secondary);
  font-weight: 400;
}

.g-card:hover .g-label {
  color: var(--accent);
}

/* ── 14. Rules ── */
.rules-head {
  display: flex;
  align-items: center;
  padding: 9px 14px;
  background: var(--card-bg);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--border);
  border-radius: var(--radius-sm);
  margin-bottom: 6px;
  font-size: 13px;
  font-weight: 500;
  color: var(--text-tertiary);
  letter-spacing: 0.02em;
}

.r-h { width: 28px; display: flex; justify-content: center; }
.r-chk { width: 56px; text-align: center; }
.r-ges { flex: 1; display: flex; align-items: center; gap: 8px; }
.r-act { flex: 1; }
.r-proc { flex: 1.2; }
.r-del { width: 34px; }

.rules-list {
  display: flex;
  flex-direction: column;
  gap: 4px;
}

.rule-row {
  display: flex;
  align-items: center;
  padding: 9px 14px;
  background: var(--card-bg);
  border: 1px solid var(--border);
  border-radius: var(--radius-sm);
  transition: border-color var(--transition);
  cursor: grab;
}

.rule-row:hover {
  border-color: rgba(var(--accent-rgb), 0.35);
}

.rule-row.off {
  opacity: 0.35;
}

.rule-row:active {
  cursor: grabbing;
}

.rule-row svg {
  fill: var(--text-tertiary);
  transition: fill var(--transition);
}

.rule-row:hover svg {
  fill: var(--text-secondary);
}

.r-badge {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 30px;
  height: 30px;
  font-size: 13px;
  color: var(--accent);
  background: rgba(var(--accent-rgb), 0.08);
  border-radius: var(--radius-xs);
  font-weight: 500;
  flex-shrink: 0;
  transition: background var(--transition), color var(--transition);
}

.rule-row:hover .r-badge {
  background: var(--accent);
  color: #ffffff;
}

.r-act {
  font-size: 13px;
  color: var(--text-primary);
  font-weight: 400;
}

.rule-del {
  width: 26px;
  height: 26px;
  border-radius: var(--radius-xs);
  border: none;
  background: none;
  color: var(--text-tertiary);
  cursor: pointer;
  opacity: 0;
  transition: opacity var(--transition), background var(--transition), color var(--transition);
  display: flex;
  align-items: center;
  justify-content: center;
}

.rule-row:hover .rule-del {
  opacity: 1;
}

.rule-del:hover {
  background: var(--danger);
  color: #ffffff;
}

.rule-select {
  padding: 7px 28px 7px 10px;
  border-radius: var(--radius-xs);
  border: 1px solid var(--input-border);
  background: var(--input-bg);
  color: var(--text-primary);
  font-size: 13px;
  font-weight: 400;
  cursor: pointer;
  outline: none;
  transition: border-color var(--transition);
  font-family: var(--font-sans);
  appearance: none;
  background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='8' height='8' viewBox='0 0 8 8'%3E%3Cpath d='M2 3L4 5L6 3' stroke='%238e8e93' stroke-width='1.2' fill='none' stroke-linecap='round' stroke-linejoin='round'/%3E%3C/svg%3E");
  background-repeat: no-repeat;
  background-position: right 8px center;
}

.rule-select:hover {
  border-color: var(--accent);
}

.rule-select:focus {
  border-color: var(--accent);
  box-shadow: 0 0 0 3px rgba(var(--accent-rgb), 0.12);
}

.rule-input {
  width: 100%;
  padding: 7px 10px;
  border-radius: var(--radius-xs);
  border: 1px solid var(--input-border);
  background: var(--input-bg);
  color: var(--text-primary);
  font-size: 13px;
  font-weight: 400;
  outline: none;
  transition: border-color var(--transition);
  font-family: var(--font-mono);
}

.rule-input:hover {
  border-color: var(--accent);
}

.rule-input:focus {
  border-color: var(--accent);
  box-shadow: 0 0 0 3px rgba(var(--accent-rgb), 0.12);
}

.rule-input::placeholder {
  color: var(--text-tertiary);
}

.add-rule-btn {
  margin-top: 14px;
  padding: 9px 20px;
  border-radius: var(--radius-sm);
  border: 1px solid var(--border);
  background: var(--card-bg);
  color: var(--accent);
  font-size: 13px;
  font-weight: 500;
  cursor: pointer;
  transition: background var(--transition), border-color var(--transition);
  font-family: var(--font-sans);
}

.add-rule-btn:hover {
  background: rgba(var(--accent-rgb), 0.08);
  border-color: rgba(var(--accent-rgb), 0.3);
}

.empty-hint {
  padding: 32px;
  text-align: center;
  color: var(--text-tertiary);
  font-size: 13px;
}

/* ── 15. Keybind Tabs ── */
.tabs {
  display: flex;
  gap: 4px;
  margin-bottom: 20px;
  background: var(--card-bg);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--border);
  border-radius: var(--radius-sm);
  padding: 3px;
  display: inline-flex;
}

.tab {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 18px;
  font-size: 13px;
  font-weight: 500;
  font-family: var(--font-sans);
  color: var(--text-secondary);
  background: transparent;
  border: none;
  border-radius: var(--radius-xs);
  cursor: pointer;
  transition: background var(--transition), color var(--transition);
}

.tab:hover {
  background: var(--nav-active-bg);
}

.tab.active {
  background: var(--card-bg-solid);
  color: var(--text-primary);
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.06);
}

.tab kbd {
  font-size: 12px;
  padding: 2px 8px;
  background: rgba(var(--accent-rgb), 0.08);
  color: var(--accent);
  border-radius: 5px;
  font-family: var(--font-mono);
  font-weight: 500;
}

.tab.active kbd {
  background: rgba(0, 0, 0, 0.05);
  color: var(--text-primary);
}

/* ── 16. Binding List ── */
.bind-list {
  display: flex;
  flex-direction: column;
  background: var(--card-bg);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  overflow: hidden;
}

.bind-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 10px 16px;
  transition: background var(--transition);
  border-bottom: 1px solid var(--border);
}

.bind-row:last-child {
  border-bottom: none;
}

.bind-row:hover {
  background: var(--nav-active-bg);
}

.bind-row.highlight {
  background: rgba(var(--accent-rgb), 0.06);
}

.bind-row.conflict {
  background: rgba(255, 149, 0, 0.06);
}

.bind-name {
  font-size: 14px;
  font-weight: 400;
  color: var(--text-primary);
  flex: 1;
}

.bind-right {
  display: flex;
  align-items: center;
  justify-content: flex-end;
  gap: 10px;
  min-width: 200px;
}

.bind-mod {
  font-size: 12px;
  color: var(--text-tertiary);
  font-family: var(--font-mono);
  font-weight: 400;
}

.key-badge {
  position: relative;
  display: inline-flex;
  align-items: center;
  cursor: pointer;
}

.key-badge kbd {
  display: inline-block;
  padding: 5px 14px;
  font-size: 13px;
  font-family: var(--font-mono);
  font-weight: 500;
  color: var(--text-primary);
  background: var(--input-bg);
  border: 1px solid var(--input-border);
  border-radius: var(--radius-xs);
  min-width: 52px;
  text-align: center;
  transition: border-color var(--transition), background var(--transition);
}

.key-badge.bound:hover kbd {
  border-color: var(--accent);
  background: rgba(var(--accent-rgb), 0.06);
}

.key-badge.empty kbd {
  color: var(--text-tertiary);
  border-style: dashed;
}

.key-badge.listening kbd {
  border-color: var(--accent);
  background: rgba(var(--accent-rgb), 0.08);
  color: var(--accent);
  animation: badge-pulse 1.2s ease-in-out infinite;
}

.key-badge.conflict kbd {
  border-color: var(--warning);
}

@keyframes badge-pulse {
  0%, 100% { box-shadow: 0 0 0 2px rgba(var(--accent-rgb), 0.1); }
  50% { box-shadow: 0 0 0 6px rgba(var(--accent-rgb), 0.15); }
}

.key-x {
  position: absolute;
  top: -4px;
  right: -4px;
  width: 16px;
  height: 16px;
  display: none;
  align-items: center;
  justify-content: center;
  background: var(--card-bg-solid);
  border: 1px solid var(--border);
  border-radius: 50%;
  cursor: pointer;
  transition: background var(--transition), border-color var(--transition), color var(--transition);
  color: var(--text-tertiary);
}

.key-badge.bound:hover .key-x {
  display: flex;
}

.key-x:hover {
  background: var(--danger);
  border-color: var(--danger);
  color: #ffffff;
}

.conflict-icon {
  display: flex;
  align-items: center;
  color: var(--warning);
  cursor: help;
}

/* ── 17. Screen Edge ── */
.edge-intro {
  font-size: 13px;
  color: var(--text-tertiary);
  line-height: 1.65;
}

.edge-list {
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.edge-row {
  display: flex;
  align-items: center;
  gap: 18px;
  padding: 18px 20px;
  background: var(--card-bg);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  transition: border-color var(--transition);
}

.edge-row:hover {
  border-color: rgba(var(--accent-rgb), 0.3);
}

.edge-icon {
  width: 46px;
  height: 46px;
  border-radius: var(--radius-sm);
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 22px;
  flex-shrink: 0;
}

.edge-icon.edge-left {
  background: rgba(var(--accent-rgb), 0.08);
  color: var(--accent);
}

.edge-icon.edge-right {
  background: rgba(255, 149, 0, 0.08);
  color: var(--warning);
}

.edge-info {
  flex: 1;
  display: flex;
  flex-direction: column;
  gap: 3px;
}

.edge-title {
  font-size: 14px;
  font-weight: 600;
  color: var(--text-primary);
}

.edge-desc {
  font-size: 13px;
  color: var(--text-tertiary);
  line-height: 1.55;
}

.edge-action-tag {
  font-size: 12px;
  color: var(--accent);
  background: rgba(var(--accent-rgb), 0.08);
  padding: 3px 12px;
  border-radius: var(--radius-xs);
  font-weight: 500;
  align-self: flex-start;
  margin-top: 3px;
}

.edge-action-desc {
  font-size: 12px;
  color: var(--text-tertiary);
  line-height: 1.55;
  margin-top: 2px;
}

.edge-control {
  flex-shrink: 0;
}

.edge-select {
  padding: 9px 30px 9px 14px;
  border-radius: var(--radius-sm);
  border: 1px solid var(--input-border);
  background: var(--input-bg);
  color: var(--text-primary);
  font-size: 13px;
  font-weight: 400;
  cursor: pointer;
  outline: none;
  min-width: 170px;
  transition: border-color var(--transition);
  font-family: var(--font-sans);
  appearance: none;
  background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='10' height='10' viewBox='0 0 10 10'%3E%3Cpath d='M2.5 3.75L5 6.25L7.5 3.75' stroke='%238e8e93' stroke-width='1.2' fill='none' stroke-linecap='round' stroke-linejoin='round'/%3E%3C/svg%3E");
  background-repeat: no-repeat;
  background-position: right 10px center;
}

.edge-select:hover {
  border-color: var(--accent);
}

.edge-select:focus {
  border-color: var(--accent);
  box-shadow: 0 0 0 3px rgba(var(--accent-rgb), 0.12);
}

.edge-tips {
  margin-top: 18px;
  padding: 16px 18px;
  background: var(--card-bg);
  border: 1px solid var(--border);
  border-radius: var(--radius-sm);
  display: flex;
  flex-direction: column;
  gap: 9px;
}

.edge-tip-item {
  display: flex;
  align-items: flex-start;
  gap: 10px;
  font-size: 12px;
  color: var(--text-tertiary);
  line-height: 1.55;
}

.edge-tip-dot {
  width: 7px;
  height: 7px;
  border-radius: 50%;
  margin-top: 5px;
  flex-shrink: 0;
}

.edge-tip-dot.vol { background: var(--accent); }
.edge-tip-dot.bright { background: var(--warning); }
.edge-tip-dot.media { background: #af52de; }
.edge-tip-dot.warn { background: var(--danger); }

/* ── 18. Toast ── */
.toast {
  position: fixed;
  bottom: 28px;
  right: 28px;
  padding: 12px 24px;
  background: var(--card-bg-solid);
  color: var(--text-primary);
  border-radius: var(--radius-sm);
  font-size: 13px;
  font-weight: 400;
  box-shadow: 0 4px 20px rgba(0, 0, 0, 0.12);
  z-index: 100;
  border: 1px solid var(--border);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
}

.toast.err {
  background: var(--danger);
  color: #ffffff;
  border-color: var(--danger);
}

.toast-enter-active {
  animation: toast-in 0.25s ease;
}

.toast-leave-active {
  animation: toast-out 0.2s ease;
}

@keyframes toast-in {
  from { opacity: 0; transform: translateY(8px); }
  to { opacity: 1; transform: translateY(0); }
}

@keyframes toast-out {
  from { opacity: 1; transform: translateY(0); }
  to { opacity: 0; transform: translateY(8px); }
}

/* ================================================================
   20. THEMES — 9 Themes with Gradient BG + Acrylic
   ================================================================ */

/* ── Default (no class) — "Crystal" ──
   Already defined in :root above. */

/* ── theme-light — "Clean White" ── */
.theme-light {
  --bg: #f5f5f7;
  --sidebar-bg: #ffffff;
  --sidebar-bg-gradient: none;
  --card-bg: rgba(255, 255, 255, 0.82);
  --card-bg-solid: #ffffff;
  --text-primary: #1d1d1f;
  --text-secondary: #424245;
  --text-tertiary: #8e8e93;
  --accent: #007aff;
  --accent-hover: #0066d6;
  --accent-rgb: 0, 122, 255;
  --border: rgba(0, 0, 0, 0.06);
  --input-bg: rgba(255, 255, 255, 0.9);
  --input-border: #d1d1d6;
  --toggle-bg: #e5e5ea;
  --danger: #ff3b30;
  --success: #34c759;
  --warning: #ff9500;
  --scrollbar-thumb: rgba(0, 0, 0, 0.12);
  --scrollbar-thumb-hover: rgba(0, 0, 0, 0.22);
  --nav-active-bg: rgba(0, 122, 255, 0.08);
  --nav-active-indicator: #007aff;
}

/* ── theme-dark — "Obsidian" ── */
.theme-dark {
  --bg: linear-gradient(135deg, #0f172a 0%, #0c1222 100%);
  --sidebar-bg: #111827;
  --sidebar-bg-gradient: linear-gradient(180deg, #111827 0%, #0a0f1a 100%);
  --card-bg: rgba(30, 41, 59, 0.6);
  --card-bg-solid: #1e293b;
  --text-primary: #f1f5f9;
  --text-secondary: #94a3b8;
  --text-tertiary: #64748b;
  --accent: #3b82f6;
  --accent-hover: #60a5fa;
  --accent-rgb: 59, 130, 246;
  --border: rgba(255, 255, 255, 0.08);
  --input-bg: rgba(15, 23, 42, 0.8);
  --input-border: rgba(255, 255, 255, 0.1);
  --toggle-bg: rgba(255, 255, 255, 0.12);
  --danger: #ef4444;
  --success: #22c55e;
  --warning: #f59e0b;
  --scrollbar-thumb: rgba(255, 255, 255, 0.1);
  --scrollbar-thumb-hover: rgba(255, 255, 255, 0.2);
  --nav-active-bg: rgba(59, 130, 246, 0.1);
  --nav-active-indicator: #3b82f6;
}

/* ── theme-blue — "Ocean" ── */
.theme-blue {
  --bg: linear-gradient(135deg, #dbeafe 0%, #bfdbfe 50%, #eff6ff 100%);
  --sidebar-bg: #ffffff;
  --sidebar-bg-gradient: linear-gradient(180deg, rgba(59, 130, 246, 0.12) 0%, rgba(37, 99, 235, 0.06) 100%);
  --card-bg: rgba(255, 255, 255, 0.75);
  --card-bg-solid: #ffffff;
  --text-primary: #1e3a5f;
  --text-secondary: #3c5a80;
  --text-tertiary: #7a9ab8;
  --accent: #2563eb;
  --accent-hover: #1d4ed8;
  --accent-rgb: 37, 99, 235;
  --border: rgba(37, 99, 235, 0.1);
  --input-bg: rgba(255, 255, 255, 0.85);
  --input-border: #bfdbfe;
  --toggle-bg: #bfdbfe;
  --danger: #ef4444;
  --success: #22c55e;
  --warning: #f59e0b;
  --scrollbar-thumb: rgba(37, 99, 235, 0.12);
  --scrollbar-thumb-hover: rgba(37, 99, 235, 0.22);
  --nav-active-bg: rgba(37, 99, 235, 0.08);
  --nav-active-indicator: #2563eb;
}

/* ── theme-green — "Forest" ── */
.theme-green {
  --bg: linear-gradient(135deg, #d1fae5 0%, #a7f3d0 50%, #ecfdf5 100%);
  --sidebar-bg: #ffffff;
  --sidebar-bg-gradient: linear-gradient(180deg, rgba(16, 185, 129, 0.1) 0%, rgba(5, 150, 105, 0.04) 100%);
  --card-bg: rgba(255, 255, 255, 0.72);
  --card-bg-solid: #ffffff;
  --text-primary: #1a3a2a;
  --text-secondary: #3c6b4e;
  --text-tertiary: #6b9f80;
  --accent: #059669;
  --accent-hover: #047857;
  --accent-rgb: 5, 150, 105;
  --border: rgba(5, 150, 105, 0.1);
  --input-bg: rgba(255, 255, 255, 0.85);
  --input-border: #a7f3d0;
  --toggle-bg: #a7f3d0;
  --danger: #ef4444;
  --success: #059669;
  --warning: #f59e0b;
  --scrollbar-thumb: rgba(5, 150, 105, 0.12);
  --scrollbar-thumb-hover: rgba(5, 150, 105, 0.22);
  --nav-active-bg: rgba(5, 150, 105, 0.08);
  --nav-active-indicator: #059669;
}

/* ── theme-purple — "Lavender" ── */
.theme-purple {
  --bg: linear-gradient(135deg, #ede9fe 0%, #ddd6fe 50%, #f5f3ff 100%);
  --sidebar-bg: #ffffff;
  --sidebar-bg-gradient: linear-gradient(180deg, rgba(139, 92, 246, 0.1) 0%, rgba(109, 40, 217, 0.04) 100%);
  --card-bg: rgba(255, 255, 255, 0.72);
  --card-bg-solid: #ffffff;
  --text-primary: #2e1a4e;
  --text-secondary: #5a3c80;
  --text-tertiary: #8b6fae;
  --accent: #7c3aed;
  --accent-hover: #6d28d9;
  --accent-rgb: 124, 58, 237;
  --border: rgba(124, 58, 237, 0.1);
  --input-bg: rgba(255, 255, 255, 0.85);
  --input-border: #ddd6fe;
  --toggle-bg: #ddd6fe;
  --danger: #ef4444;
  --success: #22c55e;
  --warning: #f59e0b;
  --scrollbar-thumb: rgba(124, 58, 237, 0.12);
  --scrollbar-thumb-hover: rgba(124, 58, 237, 0.22);
  --nav-active-bg: rgba(124, 58, 237, 0.08);
  --nav-active-indicator: #7c3aed;
}

/* ── theme-amber — "Sunset" ── */
.theme-amber {
  --bg: linear-gradient(135deg, #fef3c7 0%, #fde68a 50%, #fffbeb 100%);
  --sidebar-bg: #ffffff;
  --sidebar-bg-gradient: linear-gradient(180deg, rgba(245, 158, 11, 0.12) 0%, rgba(217, 119, 6, 0.05) 100%);
  --card-bg: rgba(255, 255, 255, 0.72);
  --card-bg-solid: #ffffff;
  --text-primary: #451a03;
  --text-secondary: #78350f;
  --text-tertiary: #a16207;
  --accent: #d97706;
  --accent-hover: #b45309;
  --accent-rgb: 217, 119, 6;
  --border: rgba(217, 119, 6, 0.1);
  --input-bg: rgba(255, 255, 255, 0.85);
  --input-border: #fde68a;
  --toggle-bg: #fde68a;
  --danger: #ef4444;
  --success: #22c55e;
  --warning: #d97706;
  --scrollbar-thumb: rgba(217, 119, 6, 0.12);
  --scrollbar-thumb-hover: rgba(217, 119, 6, 0.22);
  --nav-active-bg: rgba(217, 119, 6, 0.08);
  --nav-active-indicator: #d97706;
}

/* ── theme-rose — "Blossom" ── */
.theme-rose {
  --bg: linear-gradient(135deg, #fce7f3 0%, #fbcfe8 50%, #fdf2f8 100%);
  --sidebar-bg: #ffffff;
  --sidebar-bg-gradient: linear-gradient(180deg, rgba(236, 72, 153, 0.1) 0%, rgba(219, 39, 119, 0.04) 100%);
  --card-bg: rgba(255, 255, 255, 0.72);
  --card-bg-solid: #ffffff;
  --text-primary: #4a0e2a;
  --text-secondary: #831843;
  --text-tertiary: #be185d;
  --accent: #db2777;
  --accent-hover: #be185d;
  --accent-rgb: 219, 39, 119;
  --border: rgba(219, 39, 119, 0.1);
  --input-bg: rgba(255, 255, 255, 0.85);
  --input-border: #fbcfe8;
  --toggle-bg: #fbcfe8;
  --danger: #ef4444;
  --success: #22c55e;
  --warning: #f59e0b;
  --scrollbar-thumb: rgba(219, 39, 119, 0.12);
  --scrollbar-thumb-hover: rgba(219, 39, 119, 0.22);
  --nav-active-bg: rgba(219, 39, 119, 0.08);
  --nav-active-indicator: #db2777;
}

/* ── theme-midnight — "Cosmos" ── */
.theme-midnight {
  --bg: linear-gradient(135deg, #0c0a1d 0%, #1e1b4b 50%, #0f0a2e 100%);
  --sidebar-bg: #0e0b2e;
  --sidebar-bg-gradient: linear-gradient(180deg, rgba(99, 102, 241, 0.15) 0%, rgba(67, 56, 202, 0.06) 100%);
  --card-bg: rgba(30, 27, 75, 0.55);
  --card-bg-solid: #1e1b4b;
  --text-primary: #e0e7ff;
  --text-secondary: #a5b4fc;
  --text-tertiary: #6366f1;
  --accent: #818cf8;
  --accent-hover: #a5b4fc;
  --accent-rgb: 129, 140, 248;
  --border: rgba(255, 255, 255, 0.08);
  --input-bg: rgba(15, 10, 46, 0.7);
  --input-border: rgba(255, 255, 255, 0.1);
  --toggle-bg: rgba(255, 255, 255, 0.1);
  --danger: #f87171;
  --success: #4ade80;
  --warning: #fbbf24;
  --scrollbar-thumb: rgba(129, 140, 248, 0.15);
  --scrollbar-thumb-hover: rgba(129, 140, 248, 0.28);
  --nav-active-bg: rgba(129, 140, 248, 0.1);
  --nav-active-indicator: #818cf8;
}

/* ── Dark theme enhanced acrylic overrides ── */
.theme-dark .card,
.theme-midnight .card {
  backdrop-filter: blur(40px);
  -webkit-backdrop-filter: blur(40px);
}

.theme-dark .title-bar,
.theme-midnight .title-bar {
  backdrop-filter: blur(30px);
  -webkit-backdrop-filter: blur(30px);
}

.theme-dark .g-card,
.theme-midnight .g-card {
  backdrop-filter: blur(40px);
  -webkit-backdrop-filter: blur(40px);
}

.theme-dark .tabs,
.theme-midnight .tabs {
  backdrop-filter: blur(40px);
  -webkit-backdrop-filter: blur(40px);
}

.theme-dark .rules-head,
.theme-midnight .rules-head {
  backdrop-filter: blur(40px);
  -webkit-backdrop-filter: blur(40px);
}

.theme-dark .bind-list,
.theme-midnight .bind-list {
  backdrop-filter: blur(40px);
  -webkit-backdrop-filter: blur(40px);
}

.theme-dark .toast,
.theme-midnight .toast {
  backdrop-filter: blur(40px);
  -webkit-backdrop-filter: blur(40px);
}
</style>