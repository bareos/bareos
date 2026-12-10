<?php
/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026-2026 Bareos GmbH & Co. KG

   This program is free software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation and included
   in the file LICENSE.

   This program is distributed in the hope that it will be useful, but
   WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
   or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Affero General Public
   License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

require_once __DIR__ . '/../../vendor/autoload.php';
require_once __DIR__ . '/../../module/Restore/src/Restore/Model/Restore.php';

$input = (new \Restore\Model\Restore())->getInputFilter()->get('where');
foreach (array(
    array(str_repeat('a', 1000), true),
    array(str_repeat('a', 1001), false),
    array(str_repeat('é', 500), true),
    array(str_repeat('é', 501), false),
    array(array('x'), false),
) as list($path, $expected)) {
    $input->setValue($path);
    if ($input->isValid() !== $expected) {
        fwrite(STDERR, "Unexpected restore destination validation result\n");
        exit(1);
    }
}
