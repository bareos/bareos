import { ref, watch } from 'vue'
import { useSettingsStore } from '../stores/settings.js'

export function usePersistedTablePagination(key, defaults = {}, options = {}) {
  const settings = useSettingsStore()
  const fallbackRowsPerPage = Number.isInteger(defaults.rowsPerPage) && defaults.rowsPerPage >= 0
    ? defaults.rowsPerPage
    : 15
  const { allowedRowsPerPage } = options
  const storedRowsPerPage = settings.getTableRowsPerPage(key, fallbackRowsPerPage)
  const rowsPerPage = Array.isArray(allowedRowsPerPage)
    && !allowedRowsPerPage.includes(storedRowsPerPage)
    ? fallbackRowsPerPage
    : storedRowsPerPage

  const pagination = ref({
    ...defaults,
    rowsPerPage,
  })

  watch(() => pagination.value.rowsPerPage, (value) => {
    settings.setTableRowsPerPage(key, value)
  }, { immediate: true })

  return pagination
}
