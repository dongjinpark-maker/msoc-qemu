#!/system/bin/sh
# security_vm_lat_trace.sh (pushed to the device, run as root): ftrace around three keystore_cli_v2
# generate / sign-verify / delete cycles, to see where a VM KeyMint call spends its time
# (logs/354). Writes /data/local/tmp/lat_trace.txt.gz, then puts back the trusty events of
# the stall watch. Read it with scripts/vcpu_time.py.
T=/sys/kernel/tracing
cd $T || exit 1
echo 0 > tracing_on
echo 0 > events/enable
echo 16384 > buffer_size_kb
echo > trace
for e in sched/sched_switch sched/sched_wakeup sched/sched_waking \
         binder/binder_transaction binder/binder_transaction_received \
         vsock/virtio_transport_alloc_pkt vsock/virtio_transport_recv_pkt \
         kvm/kvm_entry kvm/kvm_exit kvm/kvm_vcpu_wakeup kvm/kvm_wfx_arm64 kvm/kvm_set_irq \
         kvm/kvm_irq_line kvm/vgic_update_irq_pending kvm/kvm_userspace_exit kvm/kvm_mmio \
         kvm/kvm_hvc_arm64 kvm/kvm_handle_hyp_req kvm/kvm_timer_update_irq \
         ipi/ipi_raise irq/irq_handler_entry \
         trusty/trusty_std_call32 trusty/trusty_std_call32_done trusty/trusty_enqueue_nop; do
  echo 1 > events/$e/enable 2>/dev/null || echo "no event $e"
done
keystore_cli_v2 delete --name=lat0 > /dev/null 2>&1
echo 1 > tracing_on
i=0
while [ $i -lt 3 ]; do
  echo "LAT gen $i" > trace_marker
  keystore_cli_v2 generate --name=lat0 > /dev/null 2>&1
  echo "LAT sign $i" > trace_marker
  keystore_cli_v2 sign-verify --name=lat0 > /dev/null 2>&1
  echo "LAT del $i" > trace_marker
  keystore_cli_v2 delete --name=lat0 > /dev/null 2>&1
  echo "LAT end $i" > trace_marker
  i=$((i+1))
done
echo 0 > tracing_on
cat trace | gzip -c > /data/local/tmp/lat_trace.txt.gz
echo 0 > events/enable
for e in trusty_enqueue_nop trusty_dequeue_nop trusty_std_call32 trusty_std_call32_done trusty_change_cpu_nice; do
  echo 1 > events/trusty/$e/enable
done
echo 8192 > buffer_size_kb
echo 1 > tracing_on
ls -l /data/local/tmp/lat_trace.txt.gz
