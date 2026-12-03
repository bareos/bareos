<!--
  bareos-webui - Bareos Web-Frontend

  @link      https://github.com/bareos/bareos
  @copyright Copyright (C) 2026-2026 Bareos GmbH & Co. KG
  @license   GNU Affero General Public License (http://www.gnu.org/licenses/)

  This program is free software: you can redistribute it and/or modify
  it under the terms of version 3 of the GNU Affero General Public License
  as published by the Free Software Foundation and included in the file
  LICENSE.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU Affero General Public License for more details.

  You should have received a copy of the GNU Affero General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
-->

<template>
  <q-banner v-if="preview.active" class="bg-info text-white text-center" data-testid="subscription-preview" role="status">
    {{ t('Subscription preview (no subscription access)') }}
  </q-banner>
</template>

<script setup>
import { useI18n } from 'vue-i18n'
import { useSubscriptionPreviewStore } from '../stores/subscriptionPreview.js'

const preview = useSubscriptionPreviewStore()
const { t } = useI18n()
</script>
