<template>
  <q-badge :color="info.color" :label="info.label" />
</template>

<script setup>
import { computed } from 'vue'
import { useI18n } from 'vue-i18n'
import { resolveJobStatusInfo } from '../utils/jobs.js'

const props = defineProps({
  status: { type: String, required: true },
})
const { t } = useI18n()

const info = computed(() => {
  const statusInfo = resolveJobStatusInfo(props.status)
  return {
    label: statusInfo.translate ? t(statusInfo.label) : statusInfo.label,
    color: statusInfo.color,
  }
})
</script>
