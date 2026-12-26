// Part of test_ir.c: virtual devices, their commands and files
static void t_devices(void)
{
    static const char *const D[] = {DEV_REMOTE, DEV_AC, DEV_FAN};
    static const int KEYS[] = {3, 4, 5};
    fresh();
    for (int i = 0; i < 3; i++)
    {
        int id = 0;
        ir_dev_full_t d = {0};
        OK(!ir_dev_save(D[i], strlen(D[i]), &id) && ir_dev_id(id) && ir_dev_id(id)->kind == i && ir_dev_count() == i + 1);
        OK(!ir_dev_load(id, &d) && d.kind == i && d.nkeys == KEYS[i] && d.keys[0].preset);
        if (i == IR_DEV_AC) OK(d.caps.modes == (1 << IR_AC_OFF | 1 << IR_AC_COOL | 1 << IR_AC_HEAT) && d.caps.fans == (1 << IR_FAN_AUTO | 1 << IR_FAN_LOW) &&
                               !d.caps.swings && d.caps.tmin == 22 && d.caps.tmax == 26 && !d.caps.half);
        if (i == IR_DEV_FAN) OK(d.speeds == 3 && ir_dev_key(&d, "osc"));
        ir_dev_free(&d);
    }
    ir_out_t o = {0};
    ir_dev_list(&o, false);
    EQ(o.p, DEV_LIST);
    ir_out_free(&o);
    ir_dev_state(&o, ir_dev_at(1));
    EQ(o.p, DEV_AC_STATE);
    ir_out_free(&o);
    ir_dev_state(&o, ir_dev_at(2));
    EQ(o.p, DEV_FAN_STATE);
    ir_out_free(&o);
    OK(!ir_dev_remove(ir_dev_at(0)->id) && ir_dev_clear_id() == 1 && ir_dev_count() == 2);
    ir_dev_cleared(1);
    OK(!ir_dev_clear_id());
}
