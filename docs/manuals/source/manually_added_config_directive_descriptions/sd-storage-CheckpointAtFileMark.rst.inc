:index:`\ <single: checkpoint at file mark>`\  Do a backup checkpoint each time a file mark is
written: when the :config:option:`sd/device/MaximumFileSize` is reached and when the volume is
changed. With data spooling, each despooling then ends with a file mark and a checkpoint. Data in
front of a file mark is safe on tape, so an interrupted backup can be resumed from the last file
mark.

For more information, check the :ref:`checkpoints-chapter` and :ref:`resume-chapter` chapters.
