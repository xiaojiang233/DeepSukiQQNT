import { useSukiGlass, SukiButton } from "./SukiGlass";
import { GlassDialog, GlassDialogContent, GlassDialogTitle, GlassDialogDescription, GlassDialogFooter } from "./liquid-glass/glass-dialog";
import { useEffect, useRef, type ReactNode } from "react";

/**
 * Native <dialog> keeps focus trapping, Escape handling and the top layer for
 * free, so confirmations stay keyboard accessible without extra dependencies.
 */
export function Modal({
  open,
  title,
  description,
  children,
  footer,
  onClose,
}: {
  open: boolean;
  title: string;
  description?: ReactNode;
  children?: ReactNode;
  footer?: ReactNode;
  onClose: () => void;
}) {
  const ref = useRef<HTMLDialogElement>(null);

  useEffect(() => {
    const dialog = ref.current;
    if (dialog && !dialog.open) dialog.showModal();
  }, [open]);

  if (!open) return null;

  return (
    <dialog
      ref={ref}
      className="modal"
      aria-labelledby="modal-title"
      onCancel={(event) => {
        event.preventDefault();
        onClose();
      }}
    >
      <header className="modal-head">
        <h2 id="modal-title">{title}</h2>
        {description && <p>{description}</p>}
      </header>
      {children && <div className="modal-body">{children}</div>}
      <footer className="modal-foot">{footer}</footer>
    </dialog>
  );
}

export function ConfirmDialog({
  open,
  title,
  description,
  children,
  confirmLabel,
  cancelLabel = "取消",
  tone = "primary",
  busy = false,
  onConfirm,
  onClose,
}: {
  open: boolean;
  title: string;
  description?: ReactNode;
  children?: ReactNode;
  confirmLabel: string;
  cancelLabel?: string;
  tone?: "primary" | "danger";
  busy?: boolean;
  onConfirm: () => void;
  onClose: () => void;
}) {
  const glass = useSukiGlass();
  if (glass) {
    return (
      <GlassDialog alert open={open} onOpenChange={next => { if (!next && !busy) onClose(); }}>
        <GlassDialogContent className="suki-confirm">
          <GlassDialogTitle>{title}</GlassDialogTitle>
          {description && <GlassDialogDescription>{description}</GlassDialogDescription>}
          {children && <div className="suki-confirm-body">{children}</div>}
          <GlassDialogFooter>
            <SukiButton type="button" className="btn btn-secondary" onClick={onClose} disabled={busy}>{cancelLabel}</SukiButton>
            <SukiButton type="button" className={tone === "danger" ? "btn btn-danger" : "btn btn-primary"}
              disabled={busy} onClick={onConfirm}>
              {busy && <span className="spinner" aria-hidden="true" />}{confirmLabel}
            </SukiButton>
          </GlassDialogFooter>
        </GlassDialogContent>
      </GlassDialog>
    );
  }
  return (
    <Modal
      open={open}
      title={title}
      description={description}
      onClose={onClose}
      footer={
        <>
          <SukiButton type="button" className="btn btn-secondary" onClick={onClose} disabled={busy} autoFocus={tone === "danger"}>
            {cancelLabel}
          </SukiButton>
          <SukiButton
            type="button"
            className={tone === "danger" ? "btn btn-danger" : "btn btn-primary"}
            onClick={onConfirm}
            disabled={busy}
            autoFocus={tone !== "danger"}
          >
            {busy && <span className="spinner" aria-hidden="true" />}
            {confirmLabel}
          </SukiButton>
        </>
      }
    >
      {children}
    </Modal>
  );
}
