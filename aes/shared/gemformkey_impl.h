/* Shared GEM field navigation. GPL-2.0-or-later.
 * Instantiated with native or checked classic object access. */
/*
 *  Routine to find the next editable text field, or a field that
 *  is marked as a default return field.
 */
FM_LINK WORD FM_FIND_FIELD(const FM_TREE *tree, WORD start_obj, WORD which)
{
    WORD obj, flag, state, inc;
    WORD            theflag;

    /* Forward from the last record has no successor to inspect. */
    if (which == FM_FORWARD &&
        (!FM_READ_FIELD(tree, start_obj, theflag, state) || (theflag & LASTOB))) return start_obj;
    obj = 0;
    flag = EDITABLE;
    inc = 1;
    switch(which)
    {
    case FM_BACKWARD:
        inc = -1;
        FALLTHROUGH;
    case FM_FORWARD:
        obj = start_obj + inc;
        break;
    case FM_DEFLT:
        flag = DEFAULT;
        break;
    }

    while (obj >= 0)
    {
        if (!FM_READ_FIELD(tree, obj, theflag, state)) return start_obj;
        if (!(theflag & HIDETREE) && !(state & DISABLED))
        {
            if (theflag & flag)
                return(obj);
        }
        if (theflag & LASTOB)
            obj = -1;
        else
            obj += inc;
    }

    return start_obj;
}


FM_LINK WORD FM_KEYBD_NAME(FM_TREE *tree, WORD obj, WORD *pchar, WORD *pnew_obj)
{
    WORD    direction;

    /* handle character */
    direction = -1;
    switch(*pchar)
    {
    case RETURN:
    case ENTER:
        obj = 0;
        direction = FM_DEFLT;
        break;
    case ARROW_UP:
        direction = FM_BACKWARD;
        break;
    case TAB:       /* shift-tab, ctrl-tab, alt-tab have the same scancode */
    case ARROW_DOWN:
        direction = FM_FORWARD;
        break;
    }

    if (direction != -1)
    {
        *pchar = 0x00;
        *pnew_obj = FM_FIND_FIELD(tree, obj, direction);
        if ((direction == FM_DEFLT) && (*pnew_obj != 0))
        {
            FM_SELECT_DEFAULT(tree,*pnew_obj);
            return FALSE;
        }
    }

    return TRUE;
}
