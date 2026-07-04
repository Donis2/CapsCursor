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
  gestureIcon: string
  action: string
  enabled: boolean
}

interface ToggleOption {
  key: string
  label: string
  desc: string
  value: boolean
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
    { id: 'key-stats', label: '按键统计' },
  ]},
  { id: 'language', label: '语言编辑', children: [
    { id: 'lang-editor', label: '语言编辑' },
  ]},
]

const expandedSections = ref<Set<string>>(new Set(['global']))
const activeNavId = ref('general-settings')

const generalToggles = ref<ToggleOption[]>([
  { key: 'mouse_gesture', label: '鼠标手势功能', desc: '启用全局鼠标右键手势', value: true },
  { key: 'capslock_enhance', label: 'Capslock功能', desc: '启用全局Capslock按键绑定', value: true },
  { key: 'key_stats', label: '按键统计', desc: '统计按键与鼠标输入行为', value: true },
])

const languageOptions = ['自动（系统默认）', '简体中文', 'English']
const themeOptions = ['跟随系统', '浅色', '深色', '蓝色', '绿色', '紫色']
const selectedLanguage = ref(0)
const selectedTheme = ref(0)

// 主题切换逻辑
const systemThemeMedia = window.matchMedia('(prefers-color-scheme: dark)')
let systemThemeListener: ((e: MediaQueryListEvent) => void) | null = null

function applyTheme(themeIndex: number) {
  const root = document.documentElement
  // 移除所有主题类
  root.classList.remove('theme-light', 'theme-dark', 'theme-blue', 'theme-green', 'theme-purple')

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
  }
}

// 监听主题变化
watch(selectedTheme, (newVal) => {
  applyTheme(newVal)
})

const advancedToggles = ref<ToggleOption[]>([
  { key: 'show_tutorial', label: '显示新手引导', desc: '开启后，下次启动时将展示新手引导界面', value: false },
  { key: 'hide_tray', label: '隐藏托盘图标', desc: '在系统任务栏隐藏图标。若需找回设置，请重新运行程序', value: false },
])

const sensitivity = ref(50)
const cancelTime = ref(1000)
const trailColor = ref('#2563eb')
const successColor = ref('#06b6d4')
const lineWidth = ref(4)

const gestureRules = ref<GestureRule[]>([
  { id: 1, gesture: '上', gestureIcon: '↑', action: '复制', enabled: true },
  { id: 2, gesture: '下', gestureIcon: '↓', action: '粘贴', enabled: true },
  { id: 3, gesture: '左', gestureIcon: '←', action: '后退', enabled: true },
  { id: 4, gesture: '右', gestureIcon: '→', action: '前进', enabled: true },
  { id: 5, gesture: '右下', gestureIcon: '└', action: '关闭窗口', enabled: true },
  { id: 6, gesture: '左下', gestureIcon: '┘', action: '关闭相似窗口', enabled: true },
  { id: 7, gesture: '/上', gestureIcon: '↗', action: '窗口最大化/还原', enabled: true },
  { id: 8, gesture: '/下', gestureIcon: '↘', action: '窗口最小化', enabled: true },
  { id: 9, gesture: '\\上', gestureIcon: '↖', action: 'Esc', enabled: true },
])

const presetGestures = [
  { icon: '↑', label: '上' }, { icon: '↓', label: '下' }, { icon: '←', label: '左' }, { icon: '→', label: '右' },
  { icon: '↗', label: '/上' }, { icon: '↘', label: '/下' }, { icon: '↖', label: '\\上' }, { icon: '↙', label: '\\下' },
  { icon: '↕', label: '上下' }, { icon: '↔', label: '左右' }, { icon: '┐', label: '左上' }, { icon: '┌', label: '右上' },
]

const blockList = ref(['cstrike.exe'])
const blockInput = ref('')

const KEY_LABELS: Record<string, string> = {
  'E': 'E', 'D': 'D', 'S': 'S', 'F': 'F', 'A': 'A', 'G': 'G',
  'P': 'P', 'OEM_1': ';', 'W': 'W', 'R': 'R', 'BACK': 'Backspace',
  'Y': 'Y', 'B': 'B', 'N': 'N', 'M': 'M',
  'I': 'I', 'K': 'K', 'J': 'J', 'L': 'L', 'U': 'U', 'O': 'O', 'H': 'H',
  'OEM_PERIOD': '.', 'OEM_COMMA': ',', 'OEM_4': '[', 'OEM_2': '/',
  'F4': 'F4', 'F6': 'F6', 'TAB': 'Tab',
  'OEM_MINUS': '-', 'OEM_PLUS': '=',
  'Q': 'Q', 'Z': 'Z',
}

const ALL_ACTIONS: ActionDef[] = [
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
  { id: 'toggle_transparency', name: '透明度切换', group: 'basic' },
  { id: 'toggle_always_on_top', name: '置顶切换', group: 'basic' },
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
  { id: 'select_right_5', name: '→ 向右选 5', group: 'lalt' },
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
]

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

const filteredActions = computed(() => ALL_ACTIONS.filter(a => a.group === activeKeyTab.value))
const modifierPrefix = computed(() => activeKeyTab.value === 'basic' ? 'Caps+' : 'Caps+LAlt+')

function toggleSection(id: string) {
  if (expandedSections.value.has(id)) expandedSections.value.delete(id)
  else expandedSections.value.add(id)
}
function selectNav(id: string) { activeNavId.value = id }
function isNavActive(id: string): boolean { return activeNavId.value === id }
function toggleSwitch(toggle: ToggleOption) { toggle.value = !toggle.value }

function addBlockItem() {
  const val = blockInput.value.trim()
  if (val && !blockList.value.includes(val)) blockList.value.push(val)
  blockInput.value = ''
}
function removeBlockItem(item: string) {
  const idx = blockList.value.indexOf(item)
  if (idx > -1) blockList.value.splice(idx, 1)
}
function toggleRule(rule: GestureRule) { rule.enabled = !rule.enabled }
function deleteRule(id: number) {
  const idx = gestureRules.value.findIndex(r => r.id === id)
  if (idx > -1) gestureRules.value.splice(idx, 1)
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

async function apiGet(path: string) { const res = await fetch(path); if (!res.ok) throw new Error(`${res.status}`); return res.json() }
async function apiPost(path: string, body: unknown) {
  const res = await fetch(path, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) })
  if (!res.ok) throw new Error(`${res.status}`); return res.json()
}

async function loadSettings() { try { settings.value = await apiGet('/api/settings') } catch (e) { showMsg('加载设置失败: ' + e, true) } }

async function updateBinding(actionId: string, newKey: string) {
  try {
    const oldKey = getBoundKey(actionId)
    const map = activeKeyTab.value === 'basic' ? settings.value.basic : settings.value.lalt
    const actionName = ALL_ACTIONS.find(a => a.id === actionId)?.name || actionId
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
      const act = ALL_ACTIONS.find(a => a.id === overriddenActionId)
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
  try { settings.value = await apiPost('/api/reset', {}); conflictActions.value = {}; showMsg('已恢复默认设置') } catch (e) { showMsg('重置失败: ' + e, true) }
}

function startListening(actionId: string) { listeningAction.value = actionId }
function showMsg(text: string, isError = false) { message.value = text; messageError.value = isError; setTimeout(() => { message.value = '' }, 4000) }

function keyEventToName(e: KeyboardEvent): string | null {
  if (['CapsLock','AltLeft','AltRight','ControlLeft','ControlRight','ShiftLeft','ShiftRight','MetaLeft','MetaRight'].includes(e.code)) return null
  if (e.code === 'Backspace') return 'BACK'; if (e.code === 'Tab') return 'TAB'
  if (e.code === 'F4') return 'F4'; if (e.code === 'F6') return 'F6'
  if (e.code === 'Semicolon') return 'OEM_1'; if (e.code === 'Slash') return 'OEM_2'
  // BracketRight is not supported by the C++ key parser; only expose keys the backend understands.
  if (e.code === 'BracketLeft') return 'OEM_4'; if (e.code === 'Quote') return 'OEM_7'
  if (e.code === 'Period') return 'OEM_PERIOD'; if (e.code === 'Comma') return 'OEM_COMMA'
  if (e.code === 'Minus') return 'OEM_MINUS'; if (e.code === 'Equal') return 'OEM_PLUS'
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
  'selection-bar': '划词工具条', 'find-cursor': '寻找鼠标', 'screen-edge': '屏幕边缘', 'key-echo': '按键回显', 'key-stats': '按键统计', 'shortcuts': '快捷键', 'lang-editor': '语言编辑',
}
const currentTitle = computed(() => pageTitles[activeNavId.value] || '设置')

const draggingRule = ref<GestureRule | null>(null)
function onDragStart(rule: GestureRule) { draggingRule.value = rule }
function onDrop(target: GestureRule) {
  if (!draggingRule.value || draggingRule.value.id === target.id) return
  const fromIdx = gestureRules.value.findIndex(r => r.id === draggingRule.value!.id)
  const toIdx = gestureRules.value.findIndex(r => r.id === target.id)
  const [moved] = gestureRules.value.splice(fromIdx, 1); gestureRules.value.splice(toIdx, 0, moved); draggingRule.value = null
}

onMounted(() => { 
  loadSettings()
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
})
</script>

<template>
  <div class="app">
    <header class="title-bar" @mousedown="onTitleBarMouseDown">
      <div class="title-brand">
        <svg width="18" height="18" viewBox="0 0 24 24" fill="none" class="logo-svg">
          <rect x="2" y="6" width="20" height="12" rx="3" stroke="currentColor" stroke-width="2"/>
          <rect x="5" y="9" width="2.8" height="2.8" rx="0.7" fill="currentColor"/>
          <rect x="9.2" y="9" width="2.8" height="2.8" rx="0.7" fill="currentColor"/>
          <rect x="13.4" y="9" width="2.8" height="2.8" rx="0.7" fill="currentColor"/>
          <rect x="17.6" y="9" width="1.5" height="5.5" rx="0.8" fill="currentColor"/>
        </svg>
        <span class="title-text">CapsCursor</span>
        <span class="title-badge">设置中心</span>
      </div>
      <div class="title-ctrl">
        <button class="win-btn" @click="onMinimize"><svg width="10" height="10" viewBox="0 0 10 2"><rect width="10" height="2" rx="1" fill="currentColor"/></svg></button>
        <button class="win-btn" @click="onToggleMaximize"><svg width="10" height="10" viewBox="0 0 10 10"><rect x="0.5" y="0.5" width="9" height="9" rx="1.5" fill="none" stroke="currentColor" stroke-width="1.3"/></svg></button>
        <button class="win-btn win-btn-close" @click="onClose"><svg width="10" height="10" viewBox="0 0 10 10"><path d="M1,1 L9,9 M9,1 L1,9" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"/></svg></button>
      </div>
    </header>

    <div class="layout">
      <nav class="sidebar">
        <template v-for="sec in navItems" :key="sec.id">
          <div class="nav-sec" :class="{ open: expandedSections.has(sec.id) }" @click="toggleSection(sec.id)">
            <span class="nav-sec-label">{{ sec.label }}</span>
            <svg width="12" height="12" viewBox="0 0 12 12" class="nav-sec-arrow"><path d="M3.5 4.5L6 7L8.5 4.5" stroke="currentColor" stroke-width="1.5" fill="none" stroke-linecap="round" stroke-linejoin="round"/></svg>
          </div>
          <div v-if="expandedSections.has(sec.id)" class="nav-sub">
            <div v-for="ch in sec.children" :key="ch.id" :class="['nav-item', { active: isNavActive(ch.id) }]" @click="selectNav(ch.id)">
              <span class="nav-dot"></span><span>{{ ch.label }}</span>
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
          <div class="card"><div class="card-title">核心功能</div>
            <div class="toggles"><div v-for="t in generalToggles" :key="t.key" class="tog-row"><div class="tog-info"><div class="tog-label">{{ t.label }}</div><div class="tog-desc">{{ t.desc }}</div></div><label :class="['switch', { on: t.value }]" @click="toggleSwitch(t)"><span class="switch-knob"></span></label></div></div>
          </div>
          <div class="card"><div class="card-title">界面个性化</div>
            <div class="form-row"><div class="form-group"><label>界面语言</label><select v-model="selectedLanguage"><option v-for="(o,i) in languageOptions" :key="i" :value="i">{{ o }}</option></select></div><div class="form-group"><label>外观主题</label><select v-model="selectedTheme"><option v-for="(o,i) in themeOptions" :key="i" :value="i">{{ o }}</option></select></div></div>
          </div>
          <div class="card card-warn"><div class="card-title warn-title">高级选项</div>
            <div class="toggles"><div v-for="t in advancedToggles" :key="t.key" class="tog-row"><div class="tog-info"><div class="tog-label">{{ t.label }}</div><div class="tog-desc">{{ t.desc }}</div></div><label :class="['switch', { on: t.value }]" @click="toggleSwitch(t)"><span class="switch-knob"></span></label></div></div>
          </div>
        </template>

        <!-- 全局屏蔽 -->
        <template v-if="activeNavId === 'global-block'">
          <div class="card"><div class="card-title">屏蔽行为</div>
            <div class="tog-row"><div class="tog-info"><div class="tog-label">全屏时停用全局功能</div><div class="tog-desc">当前前台窗口全屏时，不启动手势、寻找鼠标、Alt操作、屏幕边缘和快捷键动作。</div></div><label class="switch on"><span class="switch-knob"></span></label></div>
          </div>
          <div class="card"><div class="card-title">排除程序</div>
            <div class="block-desc">列表中的程序不会触发手势、寻找鼠标、Alt操作、屏幕边缘和快捷键动作。</div>
            <div class="block-list"><div v-for="item in blockList" :key="item" class="block-item"><span>{{ item }}</span><button class="block-del" @click="removeBlockItem(item)">×</button></div></div>
            <div class="block-add"><input v-model="blockInput" class="input" placeholder="输入程序名称，如 cs2.exe" @keydown.enter="addBlockItem"/><button class="btn-icon" @click="addBlockItem">+</button></div>
          </div>
        </template>

        <!-- 基础设置 -->
        <template v-if="activeNavId === 'basic-settings'">
          <div class="card"><div class="card-title">识别与逻辑</div>
            <div class="form-group"><div class="slider-head"><label>识别灵敏度</label><span class="val">{{ sensitivity }}</span></div><div class="hint">手势识别的灵敏程度，值越小越严格。</div><input type="range" min="10" max="100" v-model.number="sensitivity"/></div>
            <div class="form-group"><div class="slider-head"><label>停顿取消时间</label><span class="val">{{ cancelTime }} ms</span></div><div class="hint">手势开始后，鼠标停留超过设定时间则自动取消。</div><input type="range" min="300" max="3000" step="100" v-model.number="cancelTime"/></div>
          </div>
          <div class="card"><div class="card-title">视觉效果</div>
            <div class="color-row"><div class="form-group"><label>手势轨迹颜色</label><div class="hint">手势绘制时的线条颜色。</div><div class="color-wrap"><input type="color" v-model="trailColor"/><code>{{ trailColor }}</code></div></div><div class="form-group"><label>识别成功颜色</label><div class="hint">手势匹配成功时的线条颜色。</div><div class="color-wrap"><input type="color" v-model="successColor"/><code>{{ successColor }}</code></div></div></div>
            <div class="form-group"><div class="slider-head"><label>轨迹线条粗细</label><span class="val">{{ lineWidth }} px</span></div><div class="hint">设置手势轨迹线条的宽度（像素）。</div><input type="range" min="1" max="10" v-model.number="lineWidth"/></div>
          </div>
        </template>

        <!-- 轨迹管理 -->
        <template v-if="activeNavId === 'gesture-manager'">
          <div class="gesture-grid"><div v-for="g in presetGestures" :key="g.label" class="g-card"><div class="g-icon">{{ g.icon }}</div><div class="g-label">{{ g.label }}</div></div></div>
        </template>

        <!-- 全局规则 -->
        <template v-if="activeNavId === 'global-rules'">
          <div class="rules-head"><span class="r-h"></span><span class="r-chk">状态</span><span class="r-ges">手势</span><span class="r-act">执行动作</span><span class="r-del"></span></div>
          <div class="rules-list"><div v-for="rule in gestureRules" :key="rule.id" class="rule-row" draggable="true" @dragstart="onDragStart(rule)" @dragover.prevent @drop="onDrop(rule)" :class="{ off: !rule.enabled }">
            <span class="r-h"><svg width="10" height="14" viewBox="0 0 10 14"><circle cx="2.5" cy="2.5" r="1.2"/><circle cx="7.5" cy="2.5" r="1.2"/><circle cx="2.5" cy="7" r="1.2"/><circle cx="7.5" cy="7" r="1.2"/><circle cx="2.5" cy="11.5" r="1.2"/><circle cx="7.5" cy="11.5" r="1.2"/></svg></span>
            <span class="r-chk"><label :class="['switch sm', { on: rule.enabled }]" @click="toggleRule(rule)"><span class="switch-knob"></span></label></span>
            <span class="r-ges"><span class="r-badge">{{ rule.gestureIcon }}</span><span>{{ rule.gesture }}</span></span>
            <span class="r-act">{{ rule.action }}</span>
            <span class="r-del"><button class="rule-del" @click="deleteRule(rule.id)">×</button></span>
          </div></div>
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
                <span v-if="listeningAction !== act.id" class="key-x" @click.stop="unbindAction(act.id)">×</span>
              </div>
              <div v-else :class="['key-badge', 'empty', { listening: listeningAction === act.id }]" @click.stop="startListening(act.id)"><kbd>{{ listeningAction === act.id ? '...' : '未绑定' }}</kbd></div>
              <span v-if="isConflict(act.id)" class="conflict-icon" :title="getConflictTooltip(act.id)">⚠</span>
            </div>
          </div></div>
        </template>

        <template v-if="['selection-bar','find-cursor','screen-edge','key-echo','key-stats','shortcuts','lang-editor','app-rules'].includes(activeNavId)">
          <div class="empty-page"><div class="empty-icon">⚙</div><div class="empty-title">{{ currentTitle }}</div><div class="empty-desc">此功能正在开发中，敬请期待</div></div>
        </template>

        <transition name="toast"><div v-if="message" :class="['toast', { err: messageError }]">{{ message }}</div></transition>
      </main>
    </div>
  </div>
</template>

<style>
* { margin: 0; padding: 0; box-sizing: border-box; }

:root {
  --bg: #f0f4ff;
  --white: #ffffff;
  --card: #ffffff;
  --border: #dde3ed;
  --border-light: #f1f5f9;
  --input-border: #cbd5e1;
  --input-bg: #ffffff;
  --accent: #2563eb;
  --accent-light: #3b82f6;
  --accent-bg: #eff6ff;
  --accent-bg-hover: #dbeafe;
  --text: #1e293b;
  --text2: #64748b;
  --text3: #94a3b8;
  --red: #ef4444;
  --red-bg: #fef2f2;
  --amber: #f59e0b;
  --amber-bg: #fffbeb;
  --green: #22c55e;
  --shadow: 0 1px 2px rgba(0,0,0,0.04), 0 1px 3px rgba(0,0,0,0.06);
  --shadow-md: 0 4px 16px rgba(0,0,0,0.08);
  --radius: 14px;
  --radius-sm: 10px;
  --tb-h: 44px;
  --side-w: 230px;
}

body {
  font-family: 'Segoe UI', 'PingFang SC', 'Microsoft YaHei', system-ui, sans-serif;
  font-weight: 600;
  background: var(--bg);
  color: var(--text);
  user-select: none;
  overflow: hidden;
  -webkit-font-smoothing: antialiased;
  -moz-osx-font-smoothing: grayscale;
}

.app { display: flex; flex-direction: column; height: 100vh; }

/* ── Title Bar ── */
.title-bar {
  display: flex; align-items: center; height: var(--tb-h);
  background: var(--white);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border-bottom: 1px solid var(--border);
  padding: 0 4px 0 16px; flex-shrink: 0;
  -webkit-app-region: drag;
}
.title-brand { display: flex; align-items: center; gap: 8px; flex: 1; -webkit-app-region: no-drag; }
.logo-svg { color: var(--accent); }
.title-text { font-size: 16px; font-weight: 800; color: var(--text); }
.title-badge { font-size: 12px; color: var(--text2); background: var(--accent-bg); padding: 3px 10px; border-radius: 5px; font-weight: 700; }
.title-ctrl { display: flex; -webkit-app-region: no-drag; }
.win-btn { width: 46px; height: var(--tb-h); display: flex; align-items: center; justify-content: center; background: none; border: none; color: var(--text3); cursor: pointer; transition: all .15s; }
.win-btn:hover { background: var(--border-light); color: var(--text); }
.win-btn-close:hover { background: var(--red); color: #fff; }

/* ── Layout ── */
.layout { display: flex; flex: 1; overflow: hidden; }

/* ── Sidebar ── */
.sidebar { 
  width: var(--side-w); 
  background: var(--white);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border-right: 1px solid var(--border); 
  overflow-y: auto; 
  flex-shrink: 0; 
  padding: 8px; 
}
.sidebar::-webkit-scrollbar { width: 3px; }
.sidebar::-webkit-scrollbar-thumb { background: var(--border); border-radius: 2px; }

.nav-sec { display: flex; align-items: center; justify-content: space-between; padding: 10px 14px; cursor: pointer; border-radius: var(--radius-sm); transition: background .15s; }
.nav-sec:hover { background: var(--accent-bg); }
.nav-sec-label { font-size: 14px; font-weight: 800; color: var(--text2); letter-spacing: 0.6px; }
.nav-sec-arrow { color: var(--text3); transition: transform .2s; }
.nav-sec.open .nav-sec-arrow { transform: rotate(180deg); color: var(--accent); }

.nav-sub { padding: 2px 0 10px 10px; margin-left: 10px; border-left: 2px solid var(--border); }
.nav-item { display: flex; align-items: center; gap: 10px; padding: 8px 14px; border-radius: var(--radius-sm); cursor: pointer; font-size: 14px; font-weight: 600; color: var(--text2); transition: all .15s; }
.nav-item:hover { background: var(--accent-bg); color: var(--text); }
.nav-item.active { background: var(--accent-bg); color: var(--accent); font-weight: 700; }
.nav-dot { width: 6px; height: 6px; border-radius: 50%; background: var(--text3); transition: background .15s; }
.nav-item.active .nav-dot { background: var(--accent); box-shadow: 0 0 0 3px rgba(37,99,235,.15); }

/* ── Content ── */
.content { flex: 1; overflow-y: auto; padding: 28px 36px; }
.content::-webkit-scrollbar { width: 4px; }
.content::-webkit-scrollbar-thumb { background: var(--border); border-radius: 2px; }

.content-top { display: flex; align-items: center; justify-content: space-between; margin-bottom: 24px; }
.content-top h2 { font-size: 24px; font-weight: 800; color: var(--text); letter-spacing: -0.3px; }
.btn-reset { padding: 9px 20px; font-size: 14px; font-weight: 700; font-family: inherit; color: var(--accent); background: var(--accent-bg); border: 1px solid var(--accent-bg-hover); border-radius: var(--radius-sm); cursor: pointer; transition: all .15s; }
.btn-reset:hover { background: var(--accent); color: #fff; }

/* ── Card ── */
.card { 
  background: var(--card);
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--border); 
  border-radius: var(--radius); 
  padding: 28px; 
  margin-bottom: 18px; 
  box-shadow: 0 8px 32px rgba(0,0,0,0.1);
}
.card-title { font-size: 16px; font-weight: 800; color: var(--text); margin-bottom: 18px; }
.warn-title { color: var(--amber); }
.card-warn { border-color: #fde68a; }

/* ── Toggles ── */
.toggles { display: flex; flex-direction: column; }
.tog-row { display: flex; align-items: center; justify-content: space-between; padding: 12px 0; border-bottom: 1px solid var(--border-light); }
.tog-row:last-child { border-bottom: none; }
.tog-info { display: flex; flex-direction: column; gap: 3px; }
.tog-label { font-size: 15px; font-weight: 700; }
.tog-desc { font-size: 13px; color: var(--text2); line-height: 1.5; font-weight: 500; }

.switch { width: 42px; height: 24px; border-radius: 12px; background: #cbd5e1; cursor: pointer; position: relative; transition: all .2s; flex-shrink: 0; display: block; }
.switch.on { background: var(--accent); }
.switch-knob { position: absolute; top: 2px; left: 2px; width: 20px; height: 20px; border-radius: 50%; background: #fff; transition: all .2s; box-shadow: 0 1px 3px rgba(0,0,0,.15); }
.switch.on .switch-knob { left: 20px; }
.switch.sm { width: 34px; height: 20px; border-radius: 10px; }
.switch.sm .switch-knob { width: 16px; height: 16px; }
.switch.sm.on .switch-knob { left: 16px; }

/* ── Form ── */
.form-row { display: flex; gap: 16px; }
.form-group { flex: 1; display: flex; flex-direction: column; gap: 4px; margin-bottom: 18px; }
.form-group:last-child { margin-bottom: 0; }
.form-group label { font-size: 14px; font-weight: 700; color: var(--text); }
.form-group select { padding: 10px 14px; font-size: 14px; font-family: inherit; border: 1px solid var(--input-border); border-radius: var(--radius-sm); background: var(--input-bg); color: var(--text); outline: none; cursor: pointer; appearance: none; background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='12' height='12'%3E%3Cpath d='M3 4.5L6 7.5L9 4.5' stroke='%2394a3b8' stroke-width='1.5' fill='none' stroke-linecap='round' stroke-linejoin='round'/%3E%3C/svg%3E"); background-repeat: no-repeat; background-position: right 10px center; padding-right: 30px; }
.form-group select:focus { border-color: var(--accent); box-shadow: 0 0 0 3px var(--accent-bg); }
.hint { font-size: 13px; color: var(--text3); margin-bottom: 10px; font-weight: 500; }

/* ── Block List ── */
.block-desc { font-size: 14px; color: var(--text2); margin-bottom: 14px; line-height: 1.5; }
.block-list { display: flex; flex-direction: column; gap: 8px; margin-bottom: 14px; }
.block-item { display: flex; align-items: center; justify-content: space-between; padding: 10px 14px; background: var(--input-bg); border: 1px solid var(--input-border); border-radius: var(--radius-sm); font-size: 14px; font-family: 'Consolas','SF Mono',monospace; font-weight: 500; }
.block-del { width: 24px; height: 24px; border-radius: 50%; border: none; background: none; color: var(--text3); cursor: pointer; font-size: 15px; transition: all .15s; display: flex; align-items: center; justify-content: center; }
.block-del:hover { background: var(--red); color: #fff; }
.block-add { display: flex; gap: 8px; }
.input { flex: 1; padding: 10px 14px; font-size: 14px; font-family: inherit; border: 1px solid var(--input-border); border-radius: var(--radius-sm); background: var(--input-bg); color: var(--text); outline: none; }
.input:focus { border-color: var(--accent); box-shadow: 0 0 0 3px var(--accent-bg); }
.btn-icon { width: 36px; height: 36px; border-radius: var(--radius-sm); border: 1px solid var(--border); background: var(--white); color: var(--text2); font-size: 18px; cursor: pointer; transition: all .15s; }
.btn-icon:hover { background: var(--accent); color: #fff; border-color: var(--accent); }

/* ── Slider ── */
.slider-head { display: flex; align-items: center; justify-content: space-between; margin-bottom: 3px; }
.val { font-size: 14px; font-weight: 800; color: var(--accent); background: var(--accent-bg); padding: 3px 10px; border-radius: 5px; }
input[type=range] { width: 100%; height: 6px; -webkit-appearance: none; appearance: none; background: var(--input-border); border-radius: 3px; outline: none; }
input[type=range]::-webkit-slider-thumb { -webkit-appearance: none; width: 18px; height: 18px; border-radius: 50%; background: var(--accent); cursor: pointer; box-shadow: 0 1px 4px rgba(37,99,235,.3); transition: transform .15s; }
input[type=range]::-webkit-slider-thumb:hover { transform: scale(1.15); }

/* ── Color ── */
.color-row { display: flex; gap: 24px; }
.color-wrap { display: flex; align-items: center; gap: 10px; margin-top: 6px; }
input[type=color] { width: 36px; height: 36px; border: 2px solid var(--border); border-radius: var(--radius-sm); cursor: pointer; padding: 2px; background: none; }
input[type=color]:hover { border-color: var(--accent); }
.color-wrap code { font-size: 13px; font-family: 'Consolas','SF Mono',monospace; color: var(--text2); }

/* ── Gesture Grid ── */
.gesture-grid { display: grid; grid-template-columns: repeat(4, 1fr); gap: 12px; }
.g-card { background: var(--white); backdrop-filter: blur(12px); -webkit-backdrop-filter: blur(12px); border: 1px solid var(--border); border-radius: var(--radius); padding: 28px 20px; display: flex; flex-direction: column; align-items: center; gap: 12px; cursor: pointer; transition: all .2s; }
.g-card:hover { border-color: var(--accent-light); background: var(--accent-bg); transform: translateY(-2px); box-shadow: var(--shadow-md); }
.g-icon { font-size: 28px; color: var(--accent); width: 52px; height: 52px; display: flex; align-items: center; justify-content: center; background: var(--accent-bg); border-radius: 50%; }
.g-card:hover .g-icon { background: #dbeafe; }
.g-label { font-size: 14px; color: var(--text2); font-weight: 700; }

/* ── Rules ── */
.rules-head { display: flex; align-items: center; padding: 12px 16px; background: var(--bg); border: 1px solid var(--border); border-radius: var(--radius-sm); margin-bottom: 4px; font-size: 12px; font-weight: 700; color: var(--text3); letter-spacing: 0.5px; }
.r-h { width: 32px; display: flex; justify-content: center; } .r-chk { width: 56px; text-align: center; } .r-ges { flex: 1; display: flex; align-items: center; gap: 8px; } .r-act { flex: 1; } .r-del { width: 36px; }
.rules-list { display: flex; flex-direction: column; gap: 2px; }
.rule-row { display: flex; align-items: center; padding: 12px 16px; background: var(--white); backdrop-filter: blur(12px); -webkit-backdrop-filter: blur(12px); border: 1px solid var(--border); border-radius: var(--radius-sm); transition: all .15s; cursor: grab; }
.rule-row:hover { border-color: var(--accent-light); background: var(--accent-bg); }
.rule-row.off { opacity: 0.45; }
.rule-row:active { cursor: grabbing; }
.rule-row svg { fill: var(--text3); }
.rule-row:hover svg { fill: var(--text2); }
.r-badge { display: flex; align-items: center; justify-content: center; width: 30px; height: 30px; font-size: 16px; color: var(--accent); background: var(--accent-bg); border-radius: 6px; font-weight: 600; }
.r-act { font-size: 14px; color: var(--text); font-weight: 600; }
.rule-del { width: 24px; height: 24px; border-radius: 50%; border: none; background: none; color: var(--text3); cursor: pointer; font-size: 13px; opacity: 0; transition: all .15s; display: flex; align-items: center; justify-content: center; }
.rule-row:hover .rule-del { opacity: 1; }
.rule-del:hover { background: var(--red); color: #fff; }

/* ── Keybind Tabs ── */
.tabs { display: flex; gap: 4px; margin-bottom: 20px; }
.tab { display: flex; align-items: center; gap: 10px; padding: 10px 20px; font-size: 14px; font-weight: 700; font-family: inherit; color: var(--text2); background: var(--white); border: 1px solid var(--border); border-radius: var(--radius-sm); cursor: pointer; transition: all .15s; }
.tab:hover { background: var(--accent-bg); }
.tab.active { background: var(--accent); color: #fff; border-color: var(--accent); }
.tab kbd { font-size: 11px; padding: 2px 6px; background: var(--border-light); border-radius: 4px; font-family: monospace; }
.tab.active kbd { background: rgba(255,255,255,.2); }

/* ── Binding List ── */
.bind-list { display: flex; flex-direction: column; }
.bind-row { display: flex; align-items: center; justify-content: space-between; padding: 9px 16px; border-radius: var(--radius-sm); transition: all .15s; }
.bind-row:hover { background: var(--accent-bg); }
.bind-row.highlight { background: var(--accent-bg); box-shadow: inset 0 0 0 1px var(--accent-light); }
.bind-row.conflict { background: var(--amber-bg); }
.bind-name { font-size: 14px; font-weight: 600; color: var(--text); flex: 1; }
.bind-right { display: flex; align-items: center; justify-content: flex-end; gap: 8px; min-width: 230px; }
.bind-mod { font-size: 12px; color: var(--text3); font-family: monospace; font-weight: 500; }

.key-badge { position: relative; display: inline-flex; align-items: center; cursor: pointer; }
.key-badge kbd { display: inline-block; padding: 4px 10px; font-size: 12px; font-family: 'Consolas','SF Mono',monospace; font-weight: 500; color: var(--text); background: var(--input-bg); border: 1px solid var(--input-border); border-radius: 6px; min-width: 48px; text-align: center; transition: all .15s; }
.key-badge.bound:hover kbd { border-color: var(--accent); background: var(--accent-bg); }
.key-badge.empty kbd { color: var(--text3); border-style: dashed; }
.key-badge.listening kbd { border-color: var(--accent); background: var(--accent-bg); color: var(--accent); animation: pulse 1s ease-in-out infinite; }
.key-badge.conflict kbd { border-color: var(--amber); }

@keyframes pulse { 0%,100% { box-shadow: 0 0 0 3px var(--accent-bg); } 50% { box-shadow: 0 0 0 8px rgba(37,99,235,.08); } }

.key-x { position: absolute; top: -4px; right: -4px; width: 16px; height: 16px; display: none; align-items: center; justify-content: center; font-size: 10px; color: var(--text3); background: var(--white); border: 1px solid var(--border); border-radius: 50%; cursor: pointer; }
.key-badge.bound:hover .key-x { display: flex; }
.key-x:hover { background: var(--red); border-color: var(--red); color: #fff; }
.conflict-icon { font-size: 14px; color: var(--amber); cursor: help; }

/* ── Empty page ── */
.empty-page { text-align: center; padding: 60px 20px; background: var(--card); border: 1px solid var(--border); border-radius: var(--radius); }
.empty-icon { font-size: 44px; color: var(--text3); margin-bottom: 12px; }
.empty-title { font-size: 18px; font-weight: 600; color: var(--text); margin-bottom: 8px; }
.empty-desc { font-size: 13px; color: var(--text3); }

/* ── Toast ── */
.toast { position: fixed; bottom: 24px; right: 24px; padding: 10px 20px; background: var(--text); color: #fff; border-radius: var(--radius-sm); font-size: 13px; font-weight: 500; box-shadow: var(--shadow-md); z-index: 100; }
.toast.err { background: var(--red); }
.toast-enter-active { animation: toastIn .3s ease; }
.toast-leave-active { animation: toastOut .2s ease; }
@keyframes toastIn { from { opacity: 0; transform: translateY(8px); } to { opacity: 1; transform: translateY(0); } }
@keyframes toastOut { from { opacity: 1; transform: translateY(0); } to { opacity: 0; transform: translateY(8px); } }

/* ── Theme: Light (Default) ── */
.theme-light {
  --bg: linear-gradient(135deg, #f5f7fa 0%, #e4e8ec 100%);
  --white: rgba(255, 255, 255, 0.85);
  --card: rgba(255, 255, 255, 0.9);
  --border: rgba(255, 255, 255, 0.5);
  --border-light: rgba(255, 255, 255, 0.3);
  --input-border: #d1d5db;
  --input-bg: #ffffff;
  --accent: #667eea;
  --accent-light: #764ba2;
  --accent-bg: rgba(102, 126, 234, 0.1);
  --accent-bg-hover: rgba(102, 126, 234, 0.15);
  --text: #2d3748;
  --text2: #4a5568;
  --text3: #a0aec0;
  --red: #f56565;
  --red-bg: rgba(245, 101, 101, 0.1);
  --amber: #ed8936;
  --amber-bg: rgba(237, 137, 54, 0.1);
  --green: #48bb78;
}

/* ── Theme: Dark ── */
.theme-dark {
  --bg: linear-gradient(135deg, #1a202c 0%, #2d3748 100%);
  --white: rgba(45, 55, 72, 0.85);
  --card: rgba(26, 32, 44, 0.9);
  --border: rgba(74, 85, 104, 0.5);
  --border-light: rgba(74, 85, 104, 0.3);
  --input-border: #4a5568;
  --input-bg: #2d3748;
  --accent: #63b3ed;
  --accent-light: #4299e1;
  --accent-bg: rgba(99, 179, 237, 0.15);
  --accent-bg-hover: rgba(99, 179, 237, 0.2);
  --text: #e2e8f0;
  --text2: #a0aec0;
  --text3: #718096;
  --red: #fc8181;
  --red-bg: rgba(252, 129, 129, 0.15);
  --amber: #f6ad55;
  --amber-bg: rgba(246, 173, 85, 0.15);
  --green: #68d391;
}

/* ── Theme: Blue ── */
.theme-blue {
  --bg: linear-gradient(135deg, #667eea 0%, #764ba2 100%);
  --white: rgba(255, 255, 255, 0.9);
  --card: rgba(255, 255, 255, 0.95);
  --border: rgba(255, 255, 255, 0.4);
  --border-light: rgba(255, 255, 255, 0.2);
  --input-border: #d1d5db;
  --input-bg: #ffffff;
  --accent: #4299e1;
  --accent-light: #3182ce;
  --accent-bg: rgba(66, 153, 225, 0.1);
  --accent-bg-hover: rgba(66, 153, 225, 0.15);
  --text: #2c5282;
  --text2: #2b6cb0;
  --text3: #4299e1;
  --red: #e53e3e;
  --red-bg: rgba(229, 62, 62, 0.1);
  --amber: #dd6b20;
  --amber-bg: rgba(221, 107, 32, 0.1);
  --green: #38a169;
}

/* ── Theme: Green ── */
.theme-green {
  --bg: linear-gradient(135deg, #48bb78 0%, #38b2ac 100%);
  --white: rgba(255, 255, 255, 0.9);
  --card: rgba(255, 255, 255, 0.95);
  --border: rgba(255, 255, 255, 0.4);
  --border-light: rgba(255, 255, 255, 0.2);
  --input-border: #d1d5db;
  --input-bg: #ffffff;
  --accent: #38a169;
  --accent-light: #2f855a;
  --accent-bg: rgba(56, 161, 105, 0.1);
  --accent-bg-hover: rgba(56, 161, 105, 0.15);
  --text: #22543d;
  --text2: #276749;
  --text3: #48bb78;
  --red: #c53030;
  --red-bg: rgba(197, 48, 48, 0.1);
  --amber: #c05621;
  --amber-bg: rgba(192, 86, 33, 0.1);
  --green: #2f855a;
}

/* ── Theme: Purple ── */
.theme-purple {
  --bg: linear-gradient(135deg, #9f7aea 0%, #ed64a6 100%);
  --white: rgba(255, 255, 255, 0.9);
  --card: rgba(255, 255, 255, 0.95);
  --border: rgba(255, 255, 255, 0.4);
  --border-light: rgba(255, 255, 255, 0.2);
  --input-border: #d1d5db;
  --input-bg: #ffffff;
  --accent: #805ad5;
  --accent-light: #6b46c1;
  --accent-bg: rgba(128, 90, 213, 0.1);
  --accent-bg-hover: rgba(128, 90, 213, 0.15);
  --text: #44337a;
  --text2: #553c9a;
  --text3: #805ad5;
  --red: #d53f8c;
  --red-bg: rgba(213, 63, 140, 0.1);
  --amber: #dd6b20;
  --amber-bg: rgba(221, 107, 32, 0.1);
  --green: #38a169;
}
</style>
